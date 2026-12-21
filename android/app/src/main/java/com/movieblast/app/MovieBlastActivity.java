package com.movieblast.app;

import android.Manifest;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.graphics.Insets;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.SystemClock;
import android.provider.Settings;
import android.view.KeyEvent;
import android.view.InputDevice;
import android.view.WindowInsets;
import android.view.WindowManager;
import org.kit2d.Kit2DActivity;

public final class MovieBlastActivity extends Kit2DActivity {
    private static final int REQ_LEGACY_STORAGE = 1001;
    private static final String ACTION_PLAY_HANDOFF = "com.movieblast.action.PLAY_HANDOFF";
    private boolean promptedAllFilesAccess = false;
    private final Object handoffLock = new Object();
    private String[] pendingHandoff = null;
    private final RemoteDirectionInput remoteDirections = new RemoteDirectionInput();

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        captureLaunchIntent(getIntent());
        super.onCreate(savedInstanceState);

        // Keep screen awake during video playback
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        getWindow().getDecorView().setBackgroundColor(Color.parseColor("#0B0D12"));
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.VANILLA_ICE_CREAM) {
            @SuppressWarnings("deprecation")
            final int barColor = Color.parseColor("#0B0D12");
            getWindow().setStatusBarColor(barColor);
            getWindow().setNavigationBarColor(barColor);
        }

        if (mLayout != null) {
            mLayout.setBackgroundColor(Color.parseColor("#0B0D12"));
            mLayout.setOnApplyWindowInsetsListener((view, windowInsets) -> {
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
            mLayout.requestApplyInsets();
        }

        ensureStoragePermission();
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

    // Called via JNI from the SDL thread on startup and on each frame to pick up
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
        return new String[] {
            "c++_shared",
            "vlc",
            "SDL3",
            "main"
        };
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        final int key = event.getKeyCode();
        if ((key == KeyEvent.KEYCODE_DPAD_LEFT || key == KeyEvent.KEYCODE_DPAD_RIGHT) &&
                (event.getAction() == KeyEvent.ACTION_DOWN || event.getAction() == KeyEvent.ACTION_UP)) {
            remoteDirections.accept(key == KeyEvent.KEYCODE_DPAD_LEFT ? -1 : 1,
                    event.getAction() == KeyEvent.ACTION_DOWN && !event.isCanceled(),
                    event.getRepeatCount() > 0, event.getEventTime(), SystemClock.uptimeMillis(),
                    (event.getSource() & InputDevice.SOURCE_HDMI) == InputDevice.SOURCE_HDMI);
            // SDL gets one current-state snapshot per frame, rather than a repeat backlog.
            return true;
        }
        if (event.getKeyCode() != KeyEvent.KEYCODE_BACK) {
            return super.dispatchKeyEvent(event);
        }
        if (event.getAction() == KeyEvent.ACTION_UP && !event.isCanceled()) {
            onBackPressed();
        }
        return true;
    }

    // Called on the SDL thread. Contains no key history to replay after a stall.
    public long consumeRemoteDirections(int mode) {
        return remoteDirections.consume(SystemClock.uptimeMillis(), mode);
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        if (!hasFocus) remoteDirections.cancel();
        super.onWindowFocusChanged(hasFocus);
    }

    @Override
    protected void onPause() {
        remoteDirections.cancel();
        super.onPause();
    }

    @Override
    @SuppressWarnings("deprecation")
    public void onBackPressed() {
        onNativeKeyDown(KeyEvent.KEYCODE_ESCAPE);
        onNativeKeyUp(KeyEvent.KEYCODE_ESCAPE);
    }
}
