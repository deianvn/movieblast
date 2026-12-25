# MovieBlast

A cross-device **TV & Phone** network video player for **SMB/SMBS** shares, **WebDAV/WebDAVS** servers, **FTP/FTPS**, and local storage. LibVLC 3.x handles decoding, KitFS handles file access, and Kit2D handles input and presentation, including video and subtitle textures.

Use KitFS 0.2 and Kit2D 0.7.1 checkouts beside MovieBlast, or set
`MOVIEBLAST_KITFS_SOURCE_DIR` and `MOVIEBLAST_KIT2D_SOURCE_DIR`. Before the
Android build, stage the current Kit2D launcher and remote input helper:

```sh
cmake -DKIT2D_DEPENDENCY_DIR="$PWD/.deps" -DKIT2D_EXTENDED_IMAGES=OFF -P ../kit2d/cmake-modules/PrepareAndroid.cmake
```

## Key Features

- **Simple 2-Screen Interface**:
  1. **KitFS File Browser** — Auto-discovers LAN **SMB**, **WebDAV/WebDAVS**, and **FTP/FTPS** servers via mDNS/Bonjour + subnet probe, supports encrypted saved credentials for auto-reconnect, Page 1 folder favourites, Copy Path, non-blocking progress modals, configurable Cyrillic/Greek/legacy filename encoding (`E` key, `ENC` pill, or `--fs-encoding`), and adaptive TV + Phone touch navigation (tap to browse, hold item for Actions).
  2. **Minimalist Player** — Clean auto-hiding HUD with direct 1-click movie launch, per-movie saved audio & subtitle preferences (`Up` opens Playback Settings with Show Subtitles toggle, Subtitles submenu, Subtitle Encoding, Audio Streams submenu, and Filename Encoding).
- **Fast Netflix-Style 10-Second Segment Seeking**:
  - `Left` / `Right` steps cleanly across discrete 10-second segments **without waiting on the network or seeking LibVLC yet**.
  - Holding `Left` / `Right` smoothly accelerates seek speed the longer you hold (`10s → 20s → 30s → 1m → 2m` per step, always aligned to 10-second boundaries).
  - A dedicated playback worker owns VLC calls; controls and timeline rendering read cached status and submit bounded, latest-target requests.
  - A separate preview worker decodes and caches `240×135` images for the current target and nearby segments. New requests cancel obsolete previews instead of queuing the whole movie.
  - Decoded video frames use an immutable, reusable frame handoff; UI rendering does not wait on decoder locks or make another full-frame pixel copy.
  - The timeline is a continuous bar with played/remaining colors and a playhead, without segment dividers.
  - Playback commits a single seek **automatically once you finish seeking** (brief ~0.55s settle after releasing — no `Enter` required; press `Back` to cancel or `Enter` to jump immediately).
- **Zero-Overshoot Remote Control Seeking**:
  - Repeated key events never enqueue additional seek steps.
  - `SeekRepeatGate` tracks only live physical held state with clamped frame deltas (`max 1 step/frame`), so releasing the remote button stops immediately with zero queued seeks running to the end of the file on slow networks.
- **Multi-Locale Subtitles (`.srt`, MicroDVD `.sub`, SubViewer `.sub`)**:
  - Built-in verified Unicode decoding for **CP1253 (Greek)**, **ISO-8859-7 (Greek)**, **CP1251 (Cyrillic)**, **CP1250**, **CP1252**, **CP1254**, **CP1255**, **CP1256**, **CP1257**, **UTF-8**, and **UTF-16 LE/BE**.
  - Auto-discovers matching `.srt`/`.sub` sidecars on SMB/WebDAVS/Local, renders crisp outlined Unicode subtitles (CoreText on macOS), and lets you switch encodings live (`Up` or `S`) with zero network re-download.
- **FileBlast Integration**:
  - Works as **FileBlast's default video player** on Android and Desktop, automatically receiving transferred SMB/WebDAV/FTP credentials and filename encoding without pre-configuration (explicit `com.movieblast.app` Intent on Android; `--handoff-file <path>` one-shot `0600` file deleted on read on Desktop) and falling back cleanly to FileBlast's loopback HTTP stream when needed. Also registers as an Android `video/*` handler for `"Open With"`.

## Controls

The KitFS video browser filters the listing to videos and folders. Its TV actions
rail and phone action sheet contain only **Play** (resume when available) and
**Play from Beginning**. The subtitle picker shows `.srt` and `.sub` files.
Holding Up/Down moves the browser selection continuously; release stops it.

Android subtitles use Kit2D's optional `Kit2D::text` module with SDL3_ttf,
FreeType and HarfBuzz, replacing the enlarged 5×7 bitmap fallback. Noto Sans and
its license are bundled for Latin, Greek and Cyrillic; installed Android fonts
provide additional fallback glyphs when available. Subtitle textures are rendered
at the display's pixel scale, with smooth edges, a black outline and word wrapping.
Only cue, layout or display-scale changes trigger a new rendering. macOS keeps
its native CoreText renderer.

Android builds cache the pinned official SDL3_ttf 3.2.2 package under `.deps/`.
For Linux or to test the same renderer on macOS, install SDL3_ttf 3.2+ and configure
with `-DMOVIEBLAST_USE_TTF_SUBTITLES=ON`. Use the updated local Kit2D checkout
containing `Kit2D::text` (or set `MOVIEBLAST_KIT2D_SOURCE_DIR` to it).

### TV / Desktop (Remote / Gamepad / Keyboard)

| Key / Gamepad | Action |
|---|---|
| `Left` / `Right` (or D-Pad) | Step `-10s` / `+10s` (hold to accelerate; jumps automatically when finished) |
| `Enter` / `Space` / Gamepad `A` | Play/Pause (or jump immediately while scrubbing) |
| `Escape` / `Backspace` / Gamepad `B` | Cancel scrub, close overlay, or return to KitFS browser |
| `Up` | Unified Playback Settings (Show Subtitles toggle, Subtitles, Subtitle Encoding, Audio Streams, Filename Encoding) |
| `S` / Gamepad `Y` | Subtitles selector |
| `Down` / `A` / Gamepad `X` | Audio Streams selector |
| `E` (in Browser) | Cycle default KitFS filename encoding (`Auto`, `CP1251`, `CP1253`, `KOI8-R`, ...) |
| `F` | Toggle Fullscreen |
| `+` / `-` | Volume Up / Down |

On Android TV, highlight a username or password field and press the remote's **OK**
button to open the on-screen keyboard. **Back** dismisses the keyboard first.
Horizontal remote input is coalesced into its latest state before reaching the player,
so queued repeats are not replayed after release. Stale holds also expire if a remote
misses its release event.

**Playback Settings → Remote Seek** defaults to **CEC**. Existing **Auto** settings
also use CEC behavior. **Normal** remains available for hold acceleration.

In CEC mode, distinct consecutive Left/Right clicks step by **10s × 3, 20s × 3,
30s × 3, then 60s per click** (capped at one minute). A **900ms pause** or reversal restores a
10-second step. Holding does not advance the preview. The preview shows the next
step size; **OK** applies the selected position once, and **Back** cancels. There
is no automatic commit in this mode, and Up/Down keep their existing menu actions.

### Phone / Touchscreen (`--phone` or Android Phone)

- **KitFS Mobile Browser** (`kitfs::ui::LayoutMode::Phone`): tap folders/videos to open, drag vertically for pixel-smooth scrolling, flick to coast with decelerating momentum, tap `< BACK` to go up, hold finger (`~0.45s`) over any file/folder for the **Context Actions Sheet** (including ZIP/RAR Extract). Touching a coasting list stops it without opening a video.
- **Video Playback**:
  - **Double-Tap Left Side** (`< 35%` width): seek backward `-10s` (follow-up taps while scrubbing stack `-20s`, `-30s`, ... with preview thumbnail and auto-jump once you stop tapping; hold to accelerate).
  - **Double-Tap Right Side** (`> 65%` width): seek forward `+10s` (follow-up taps while scrubbing stack `+20s`, `+30s`, ... with preview thumbnail and auto-jump; hold to accelerate).
  - **Single Tap** anywhere on the video: **Pause / Resume** (center is instant; sides wait briefly to detect double-tap; tapping center while scrubbing jumps immediately).
  - **Tap / Drag Timeline**: jump directly to any 10-second segment.
  - **Top `< BACK` / `MENU`**: return to files or open Playback Settings (Subtitles, Audio, Encoding).

## Build & Test

### Playback compatibility

Playback open/close, seeking, play/pause, volume, track queries and fallback run on
the playback worker. UI calls return immediately, even while the backend is busy;
pending seek targets are replaced with the newest target. Preview loading uses its
own worker and cancellation revision. Input handlers only update the scrub target
and mark preview work pending; after input and hold-repeat processing, each UI
frame submits at most one preview request for the final target. Cancelling or
committing before submission drops that pending preview. Stopping/replacing a
preview does not join that worker on the controls thread. Worker joins happen
only at final shutdown.
Android preview decoding runs at lower priority to leave CPU time for controls and
playback. The ten-second seek grid remains available behind the continuous timeline.
Android playback uses MediaCodec direct rendering to a native video surface,
avoiding CPU readback and RGBA conversion. A transparent Kit2D window overlays
the controls and external subtitles, with a second native surface for embedded
subtitles. The native surfaces preserve aspect ratio and pixel
aspect ratio. Desktop playback keeps its existing RGBA texture path. Unsupported
hardware codecs can still use VLC's software decoder with native surface output.
Preview decoding stays software-only so it does not compete for the playback
hardware decoder. Android logs decoded/displayed/dropped frame counters every
five seconds to diagnose decoding separately from network buffering.
Surface recreation reattaches the video track while keeping audio, playback
position and pause state; CPU frame callbacks are not used on Android.

Playback Settings includes a **Playback Mode** selector, saved separately for each movie:

- **Auto** keeps VLC's normal container reader for most files and selects FFmpeg's
  `avformat` reader for remote `.ts`, `.m2ts`, and `.mts` files. If the selected reader
  reports a playback error, Auto reopens the source with the other reader, once,
  retaining the last playback position, pause state, and volume.
- **VLC** explicitly uses VLC's normal container selection.
- **VLC + FFmpeg** explicitly uses FFmpeg's container reader through LibVLC.

These are alternative readers within VLC, rather than separately bundled playback engines.
Switching mode reopens the current movie at the same position and preserves pause and volume.
The source is streamed through KitFS; the entire movie is not copied into app storage.

VLC 3's custom-input API does not advertise fast seeking, even when the supplied stream
supports byte seeks. VLC's native transport-stream reader consequently skips duration
probing and rejects time seeks on that input. FFmpeg's reader supports duration detection
and seeking through the same callbacks. Seek previews use this compatibility choice too.

### Desktop (macOS / Linux)

```sh
cmake -S . -B build
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

Launch directly, preview Phone mode on desktop, or pre-mount an SMB/WebDAVS share:

```sh
./build/movieblast
./build/movieblast --phone
./build/movieblast --mount "NAS=smb://192.168.1.50/Movies" --mount "Cloud=webdavs://dav.example.com/movies" --fs-encoding cp1251
./build/movieblast /path/to/movie.mkv --sub /path/to/movie.el.srt --sub-encoding cp1253
```

### Android (Phone & Android TV, with LibVLC)

The debug APK is universal: ARM64 (`arm64-v8a`) and ARM32 (`armeabi-v7a`),
with the matching LibVLC native library linked and packaged for each ABI.
KitFS's curl/Mbed TLS backend is enabled for WebDAV/WebDAVS and FTP/FTPS,
including authenticated playback handed off from FileBlast. The first native
configure downloads the pinned dependencies. HTTPS verifies server certificates
against Android's system trust store.
The build requires the staged LibVLC library for every selected ABI; it fails
instead of silently substituting the mock player when a library is missing.

```sh
cd android
./gradlew :app:assembleDebug
adb install -r app/build/outputs/apk/debug/app-debug.apk
```
