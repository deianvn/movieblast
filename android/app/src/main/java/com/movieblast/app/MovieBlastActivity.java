package com.movieblast.app;

import android.Manifest;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.graphics.Insets;
import android.graphics.PixelFormat;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.provider.Settings;
import android.view.WindowInsets;
import android.view.WindowManager;
import android.view.SurfaceView;
import android.widget.RelativeLayout;
import org.kit2d.Kit2DActivity;
import org.videolan.libvlc.AWindow;

public final class MovieBlastActivity extends Kit2DActivity {
    private static final int REQ_LEGACY_STORAGE = 1001;
    private static final String ACTION_PLAY_HANDOFF = "com.movieblast.action.PLAY_HANDOFF";
    private boolean promptedAllFilesAccess = false;
    private final Object handoffLock = new Object();
    private String[] pendingHandoff = null;
    private final Object videoWindowLock = new Object();
    private static final class PlaybackVideoWindow extends AWindow {
        private volatile int surfaceGeneration;

        PlaybackVideoWindow(SurfaceCallback callback) {
            super(callback);
        }
    }

    private PlaybackVideoWindow videoWindow;
    private SurfaceView videoSurface;
    private SurfaceView subtitleSurface;
    private boolean videoSurfaceReady;
    private int videoWidth;
    private int videoHeight;
    private int visibleVideoWidth;
    private int visibleVideoHeight;
    private int videoSarNum = 1;
    private int videoSarDen = 1;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        captureLaunchIntent(getIntent());
        super.onCreate(savedInstanceState);
        createVideoWindow();

        // Keep screen awake during video playback
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        getWindow().getDecorView().setBackgroundColor(Color.parseColor("#0B0D12"));
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.VANILLA_ICE_CREAM) {
            @SuppressWarnings("deprecation")
            final int barColor = Color.parseColor("#0B0D12");
            getWindow().setStatusBarColor(barColor);
            getWindow().setNavigationBarColor(barColor);
        }

        if (contentView() != null) {
            contentView().setBackgroundColor(Color.parseColor("#0B0D12"));
            contentView().setOnApplyWindowInsetsListener((view, windowInsets) -> {
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                    Insets safe = windowInsets.getInsets(
                            WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
                    view.setPadding(safe.left, safe.top, safe.right, safe.bottom);
                } else {
                    @SuppressWarnings("deprecation")
                    int left = windowInsets.getSystemWindowInsetLeft();
                    @SuppressWarnings("deprecation")
                    int top = windowInsets.getSystemWindowInsetTop();
                    @SuppressWarnings("deprecation")
                    int right = windowInsets.getSystemWindowInsetRight();
                    @SuppressWarnings("deprecation")
                    int bottom = windowInsets.getSystemWindowInsetBottom();
                    view.setPadding(left, top, right, bottom);
                }
                return windowInsets;
            });
            contentView().requestApplyInsets();
        }
        ensureStoragePermission();
    }

    private void createVideoWindow() {
        videoSurface = new SurfaceView(this);
        videoSurface.setFocusable(false);
        RelativeLayout.LayoutParams params = new RelativeLayout.LayoutParams(
                RelativeLayout.LayoutParams.MATCH_PARENT, RelativeLayout.LayoutParams.MATCH_PARENT);
        params.addRule(RelativeLayout.CENTER_IN_PARENT);
        mLayout.addView(videoSurface, 0, params);
        subtitleSurface = new SurfaceView(this);
        subtitleSurface.setFocusable(false);
        subtitleSurface.setZOrderMediaOverlay(true);
        subtitleSurface.getHolder().setFormat(PixelFormat.TRANSLUCENT);
        mLayout.addView(subtitleSurface, 1, new RelativeLayout.LayoutParams(params));
        mSurface.setZOrderOnTop(true);
        mSurface.getHolder().setFormat(PixelFormat.TRANSLUCENT);
        videoWindow = new PlaybackVideoWindow(new AWindow.SurfaceCallback() {
            @Override
            public void onSurfacesCreated(AWindow window) {
                android.util.Log.i("MovieBlastVideo", "Native video surface ready");
                synchronized (videoWindowLock) {
                    videoSurfaceReady = true;
                    videoWindow.surfaceGeneration = Math.abs(videoWindow.surfaceGeneration) + 1;
                    videoWindowLock.notifyAll();
                }
            }

            @Override
            public void onSurfacesDestroyed(AWindow window) {
                synchronized (videoWindowLock) {
                    videoSurfaceReady = false;
                    videoWindow.surfaceGeneration = -Math.abs(videoWindow.surfaceGeneration);
                }
            }
        });
        attachVideoWindow();
        mLayout.addOnLayoutChangeListener((view, left, top, right, bottom, oldLeft, oldTop, oldRight, oldBottom) -> {
            if (right - left != oldRight - oldLeft || bottom - top != oldBottom - oldTop)
                layoutVideoWindow();
        });
    }

    private void attachVideoWindow() {
        videoWindow.setVideoView(videoSurface);
        videoWindow.setSubtitlesView(subtitleSurface);
        videoWindow.attachViews((window, width, height, visibleWidth, visibleHeight, sarNum, sarDen) -> {
            videoWidth = width;
            videoHeight = height;
            visibleVideoWidth = visibleWidth;
            visibleVideoHeight = visibleHeight;
            videoSarNum = sarNum > 0 ? sarNum : 1;
            videoSarDen = sarDen > 0 ? sarDen : 1;
            layoutVideoWindow();
        });
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (videoWindow != null && !videoWindow.areViewsAttached()) attachVideoWindow();
    }

    private void layoutVideoWindow() {
        final int width = mLayout.getWidth();
        final int height = mLayout.getHeight();
        if (width <= 0 || height <= 0) return;
        videoWindow.setWindowSize(width, height);
        if (videoWidth <= 0 || videoHeight <= 0 || visibleVideoWidth <= 0 || visibleVideoHeight <= 0) return;
        final double aspect = (double) visibleVideoWidth * videoSarNum / visibleVideoHeight / videoSarDen;
        int displayWidth = width;
        int displayHeight = (int) Math.round(width / aspect);
        if (displayHeight > height) {
            displayHeight = height;
            displayWidth = (int) Math.round(height * aspect);
        }
        RelativeLayout.LayoutParams params = new RelativeLayout.LayoutParams(displayWidth, displayHeight);
        params.addRule(RelativeLayout.CENTER_IN_PARENT);
        videoSurface.setLayoutParams(params);
        videoSurface.getHolder().setFixedSize(videoWidth, videoHeight);
        subtitleSurface.setLayoutParams(new RelativeLayout.LayoutParams(params));
        subtitleSurface.getHolder().setFixedSize(videoWidth, videoHeight);
    }

    // Called on the playback worker; waiting never blocks controls or rendering.
    public AWindow acquireVideoWindow() throws InterruptedException {
        final long deadline = android.os.SystemClock.uptimeMillis() + 5000;
        synchronized (videoWindowLock) {
            while (!videoSurfaceReady) {
                long remaining = deadline - android.os.SystemClock.uptimeMillis();
                if (remaining <= 0) throw new IllegalStateException("Android video surface is not ready");
                videoWindowLock.wait(remaining);
            }
            return videoWindow;
        }
    }

    @Override
    protected void onDestroy() {
        super.onDestroy();
        if (videoWindow != null && videoWindow.areViewsAttached()) videoWindow.detachViews();
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        captureLaunchIntent(intent);
    }

    private void captureLaunchIntent(Intent intent) {
        if (intent == null) {
            return;
        }
        final String action = intent.getAction();
        if (ACTION_PLAY_HANDOFF.equals(action)) {
            final String mediaUri = safeExtra(intent, "media_uri");
            final String fallbackUrl = safeExtra(intent, "fallback_stream_url");
            if (mediaUri.isEmpty() && fallbackUrl.isEmpty()) {
                return;
            }
            final String[] payload = new String[] {
                mediaUri,
                fallbackUrl,
                safeExtra(intent, "display_title"),
                safeExtra(intent, "filename_encoding"),
                safeExtra(intent, "cred_username"),
                safeExtra(intent, "cred_password"),
                safeExtra(intent, "cred_domain"),
                intent.getBooleanExtra("has_credentials", false) ? "1" : "0",
                intent.getBooleanExtra("save_credentials", false) ? "1" : "0",
                safeExtra(intent, "subtitle_uri")
            };
            synchronized (handoffLock) {
                pendingHandoff = payload;
            }
            return;
        }

        if (Intent.ACTION_VIEW.equals(action)) {
            final Uri data = intent.getData();
            if (data == null) {
                return;
            }
            String mediaUri = "";
            String fallbackUrl = "";
            String title = safeExtra(intent, "title");
            final String scheme = data.getScheme() != null ? data.getScheme().toLowerCase() : "";
            if ("file".equals(scheme)) {
                mediaUri = data.getPath() != null ? data.getPath() : "";
            } else if ("http".equals(scheme) || "https".equals(scheme)) {
                fallbackUrl = data.toString();
            } else if ("content".equals(scheme)) {
                final String directPath = safeExtra(intent, "fileblast_local_path");
                if (!directPath.isEmpty()) {
                    mediaUri = directPath;
                }
            }
            if (title.isEmpty() && data.getLastPathSegment() != null) {
                title = data.getLastPathSegment();
            }
            if (mediaUri.isEmpty() && fallbackUrl.isEmpty()) {
                return;
            }
            final String[] payload = new String[] {
                mediaUri,
                fallbackUrl,
                title,
                "",
                "",
                "",
                "",
                "0",
                "0",
                ""
            };
            synchronized (handoffLock) {
                pendingHandoff = payload;
            }
        }
    }

    private static String safeExtra(Intent intent, String key) {
        final String v = intent.getStringExtra(key);
        return v != null ? v : "";
    }

    // Called via JNI from the render thread on startup and on each frame to pick up
    // FileBlast handoffs (including warm singleTask launches via onNewIntent).
    public String[] consumePendingHandoff() {
        synchronized (handoffLock) {
            final String[] result = pendingHandoff;
            pendingHandoff = null;
            return result;
        }
    }

    private void ensureStoragePermission() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            if (!Environment.isExternalStorageManager() && !promptedAllFilesAccess) {
                promptedAllFilesAccess = true;
                try {
                    Intent intent = new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION);
                    intent.setData(Uri.parse("package:" + getPackageName()));
                    startActivity(intent);
                } catch (Exception ignored) {
                    try {
                        startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
                    } catch (Exception ignoredAgain) {
                        // Continue with network sources if unavailable
                    }
                }
            }
        } else if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) {
            if (checkSelfPermission(Manifest.permission.READ_EXTERNAL_STORAGE)
                    != PackageManager.PERMISSION_GRANTED) {
                requestPermissions(
                        new String[] {
                            Manifest.permission.READ_EXTERNAL_STORAGE,
                            Manifest.permission.WRITE_EXTERNAL_STORAGE
                        },
                        REQ_LEGACY_STORAGE);
            }
        }
    }

    @Override
    protected String[] getLibraries() {
        String[] runtime = super.getLibraries();
        String[] libraries = new String[runtime.length + 3];
        libraries[0] = "c++_shared";
        libraries[1] = "vlc";
        libraries[2] = "vlcjni";
        System.arraycopy(runtime, 0, libraries, 3, runtime.length);
        return libraries;
    }

    @Override
    protected boolean coalesceRemoteDirections() {
        return true;
    }

    @Override
    protected boolean handleBackAsEscape() {
        return true;
    }
}
