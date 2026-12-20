# MovieBlast

A minimalist, TV-first network video player for **SMB/SMBS** shares and **WebDAV/WebDAVS** servers, powered by **LibVLC 3.x**, **KitFS**, **`kit2d` v0.7**, and **SDL3**.

## Key Features

- **Simple 2-Screen Interface**:
  1. **KitFS File Browser** — Auto-discovers LAN **SMB**, **WebDAV/WebDAVS**, and **FTP/FTPS** servers via mDNS/Bonjour + subnet probe, supports encrypted saved credentials for auto-reconnect, Page 1 folder favourites, Copy Path, non-blocking progress modals, configurable Cyrillic/Greek/legacy filename encoding (`E` key, `ENC` pill, or `--fs-encoding`), and adaptive TV + Phone touch navigation (tap to browse, hold item for Actions).
  2. **Minimalist Player** — Clean auto-hiding HUD with direct 1-click movie launch, per-movie saved audio & subtitle preferences (`Up` opens Playback Settings with Show Subtitles toggle, Subtitles submenu, Subtitle Encoding, Audio Streams submenu, and Filename Encoding).
- **Fast Netflix-Style 10-Second Segment Seeking**:
  - `Left` / `Right` steps cleanly across discrete 10-second segments **without waiting on the network or seeking LibVLC yet**.
  - Holding `Left` / `Right` smoothly accelerates seek speed the longer you hold (`10s → 20s → 30s → 1m → 2m` per step, always aligned to 10-second boundaries).
  - Background asynchronous `ThumbnailService` decodes and caches `240×135` 10-second preview images around your highlighted segment.
  - Playback commits a single seek **automatically once you finish seeking** (brief ~0.55s settle after releasing — no `Enter` required; press `Back` to cancel or `Enter` to jump immediately).
- **Zero-Overshoot Remote Control Seeking**:
  - OS key-repeat floods (`ev.key.repeat == true`) are completely dropped.
  - `SeekRepeatGate` tracks only live physical held state with clamped frame deltas (`max 1 step/frame`), so releasing the remote button stops immediately with zero queued seeks running to the end of the file on slow networks.
- **Multi-Locale Subtitles (`.srt`, MicroDVD `.sub`, SubViewer `.sub`)**:
  - Built-in verified Unicode decoding for **CP1253 (Greek)**, **ISO-8859-7 (Greek)**, **CP1251 (Cyrillic)**, **CP1250**, **CP1252**, **CP1254**, **CP1255**, **CP1256**, **CP1257**, **UTF-8**, and **UTF-16 LE/BE**.
  - Auto-discovers matching `.srt`/`.sub` sidecars on SMB/WebDAVS/Local, renders crisp outlined Unicode subtitles (CoreText on macOS), and lets you switch encodings live (`Up` or `S`) with zero network re-download.

## Controls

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

## Build & Test

```sh
cmake -S . -B build
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

Launch directly or pre-mount an SMB/WebDAVS share:

```sh
./build/movieblast
./build/movieblast --mount "NAS=smb://192.168.1.50/Movies" --mount "Cloud=webdavs://dav.example.com/movies" --fs-encoding cp1251
./build/movieblast /path/to/movie.mkv --sub /path/to/movie.el.srt --sub-encoding cp1253
```
