# Changelog

The changes of each release. Versions before V2.1 are described in the README's « New in » sections.

## V2.1

### Steam Deck and Linux PCs: an AppImage
Requested by X-static in [issue #12](https://github.com/kazar-root/LunaONE/issues/12). See [docs/STEAMDECK.md](docs/STEAMDECK.md).
- **`LunaONE-V2.1-Linux-x86_64.AppImage`** holds the GTK application and its libraries in one file, for SteamOS 3.5+, Ubuntu 24.04+, Debian 12+ and other recent distributions. `scripts/appimage/build.sh` builds it.
- **Full screen in Gaming Mode**, in the library and in games, whatever the setting.
- **Steam's « Exit game »** ends LunaONE, and the game on Luna with it. SDL kept the request (SIGTERM) to itself before.
- **A faster picture** when the game is shown smaller than it is sent, as 1080p on the Deck's 800 lines: about 2.5 ms instead of 18 per picture (measured in a virtual machine). Also on FreeBSD.
- **The screen stays on during a game** on Linux desktops, through `org.freedesktop.ScreenSaver`.
- **Updates from Settings › About**: the new AppImage replaces the old one under the same name, so Steam's entry keeps working.

### Handhelds: the interface on the GPU
These changes cover KNULLI, ROCKNIX and other aarch64 Linux handhelds.
- **The library is drawn with SDL's renderer** (OpenGL ES) instead of the software rasteriser. This is `RenderGpu`, beside `Render`, in `app/knulli/canvas.cpp`, and both draw the same `Paint` list as every other platform.
  - Glyphs, pictures, rounded corners and gradients are uploaded once as textures, then drawn with `SDL_RenderCopy`.
  - Outlines and icons are anti-aliased triangles drawn with `SDL_RenderGeometry`.
  - The on-screen keyboard's paths, the starry sky and the sign-in backdrop are rasterised once and kept as textures.
  - On a Powkiddy RGB30 (RK3566, Mali-G52), a frame went from 113–215 ms to about 6.6 ms.
  - Written by **Kronos256** in [pull request #9](https://github.com/kazar-root/LunaONE/pull/9), whose seven commits are kept with their authorship.
  - V2.1 adds:
    - the Path, Space and Backdrop paints;
    - smooth outlines, with strokes inside their box as the rasteriser draws them;
    - rounded corners that follow the box when a picture fills it;
    - bounded caches for the glyphs and masks;
    - at most three new pictures uploaded per frame.
- **When the GPU path is used.** It runs on any hardware renderer that has `SDL_RenderGeometry` (SDL 2.0.18+), not only one named `opengles2`. Otherwise LunaONE falls back to the processor by itself.
  - **Settings › Advanced settings › Interface › Interface on the GPU** is on by default.
  - `LUNAONE_UI_CPU=1` forces the processor.
  - `runtime.log` records the choice (`ui_renderer`).
- **Textures are released:**
  - before a game starts;
  - when the setting is turned off;
  - when the GPU is reset (`SDL_RENDER_DEVICE_RESET`);
  - before the renderer is destroyed.
- **The main loop**:
  - wakes at once for an input event instead of sleeping out the frame;
  - presents once per vblank with no extra sleep;
  - reads the settings only after they were saved, not every frame;
  - redraws only when something changed.

### Memory
- **New `ByteLru` cache** (`app/src/ui/byte_lru.hpp`): bounded by bytes, least recently used first out.
  - It holds the decoded pictures, the resized ones and the GPU textures on KNULLI.
  - It holds the decoded pictures on Linux and FreeBSD.
  - It holds the WIC pictures and Direct2D bitmaps on Windows.
  - Before V2.1, the Linux, FreeBSD and Windows caches grew with every cover seen.
- **The macOS, iOS and Android caches** were already bounded, and now follow the same setting.
- **New Artwork cache setting** (Settings › Advanced settings › Interface): Automatic, 24, 48, 64, 96 or 128 MB. Automatic picks from the device's memory (`app/src/ui/artwork_memory.cpp`):
  - 24 MB under 1 GB;
  - 48 MB up to 3 GB, with 24 MB of resized pictures and 32 MB of textures (Kronos256's measures);
  - then 64, 96 and 128 MB.
- **A picture already on the GPU** no longer needs its decoded copy. It is fetched again, from the disk cache, only when its textures are gone too.
- **Android releases the pictures:**
  - all of them when Android is about to stop the app in the background (`TRIM_MEMORY_COMPLETE`);
  - all but the most recent quarter when a game starts, when memory runs low, or when the app goes to the background.

### Android: video engine
- **Device probe** (`DeviceVideo.java`), recorded as `device_video` in `runtime.log`. It reads:
  - the H.264 decoder, and whether it is hardware;
  - low-latency support;
  - the memory;
  - which of 720p30, 1080p30, 720p60 and 1080p60 the decoder can sustain (performance points, achievable frame rates, supported sizes).
- **Automatic quality stays within the measured limits**, and within the learned history.
- **Settings › Advanced settings › Video optimization › Video engine**:
  - **Automatic** (default): vendor low-latency keys only for the decoder's own vendor.
  - **Performance**: every vendor's keys, plus `priority` and `operating-rate`.
  - **Compatibility**: at most 720p, 30 FPS and 10 Mbit/s, with the decoder's standard mode.
- **Decoder watchdog.** No output for 2.5 s (4 s before the first picture), or refused input, restarts the decoder. Each restart goes one step further: standard mode, then the software decoder (`c2.android.avc.decoder` / `OMX.google.h264.decoder`). There are at most 4 restarts per game, logged as `video_decoder_restart`.
- **Decoder pressure** (`app/src/stream/decoder_pressure.hpp`). When the decoder falls behind:
  - the REMB ceiling sent to Luna drops by 25 %, at most every 4 s, down to a quarter of it (never below 2 Mbit/s);
  - after 20 s without trouble, it climbs back by 10 % every 10 s.
  - libpeer gains `peer_connection_set_receive_ceiling`.
- **Learned history** (`app/src/core/decoder_history.cpp`, `decoder_history.txt`):
  - a troubled game lowers the next game's limits one step, out of three steps;
  - three clean games of 2 minutes raise them one step.
- **Maximum quality mode is delay-aware.** When the RTT stays well above its floor for 4 reports, the request drops to 85 %, never below half the ceiling. It then climbs back by 6 % every 2 clean reports. Losses are handled as before.

### PlayStation Portal edition
- **`LunaONE-V2.1-Android-PSPortal.apk`**, built with `LUNAONE_ANDROID_EDITION=psportal app/android/build-apk.sh`. It is the same app, package and signature, with the manifest flag `app.lunacore.edition = psportal` (`TvUi.portal`). The flag gives:
  - landscape only;
  - PlayStation button names from the first screen (`SceneHost::DefaultControllerFamily`), and built-in controls without a USB vendor taken as Sony ones;
  - no on-screen controller or its settings;
  - updates from `-Android-PSPortal.apk` (`SetUpdateAssetSuffix`).
- Not run on a real Portal yet: see [docs/PLAYSTATION.md](docs/PLAYSTATION.md).

### Every platform
- **D-pad repeat** in the library: 250 ms, then every 60 ms (Kronos256).
- **Settings:**
  - new rows: Interface on the GPU (KNULLI, Android), Artwork cache, and Video engine (Android);
  - translated into the 10 languages;
  - older settings files load unchanged.

### Project
- **[docs/PLAYSTATION.md](docs/PLAYSTATION.md)**: the PlayStation Portal edition, how it installs and what is not checked yet; why there is no PS5 version, where PS5 homebrew stands, and what a port would need.
- **The app icons** use the purple LunaONE logo on every system; inside the app, the V2.0 night logo stays.
