# LunaONE on Steam Deck and Linux PCs (AppImage)

`LunaONE-V2.1-Linux-x86_64.AppImage` is one file that holds LunaONE and the libraries it needs. It runs without installing anything, and without changing SteamOS's read-only system.

## Install on a Steam Deck

1. Press the **STEAM** button, then **Power › Switch to Desktop**.
2. Open a browser and download the AppImage from the [releases page](https://github.com/kazar-root/LunaONE/releases/latest). Move it to a folder where it can stay, such as `/home/deck/Applications`.
3. Right-click the file, choose **Properties › Permissions**, and tick **Is executable**.
4. Double-click it once to check that LunaONE opens.
5. In Steam, choose **Games › Add a Non-Steam Game to My Library › Browse**, show all files, and select the AppImage.
6. Go back to **Gaming Mode**. LunaONE is in **Library › Non-Steam**.

To sign in, create a code in LunaONE and scan the QR code with a phone. Nothing has to be typed on the Deck.

### The controls

In Gaming Mode, Steam presents the Deck's controls to LunaONE as an Xbox controller. If a button does nothing, open the game's controller settings in Steam and choose the **Gamepad** layout.

| Deck | LunaONE |
| --- | --- |
| A, B, X, Y, sticks, D-pad, L1/R1, L2/R2, L3/R3 | The same buttons of an Xbox controller |
| View (⧉) + Menu (☰) | The on-screen keyboard; held 5 seconds, it leaves the game |
| L1 + R1 + View | The stream's information |
| Touch screen | Menus, and the on-screen controller in game |

LunaONE always fills the screen in Gaming Mode. In Desktop Mode, **F11** or the maximize button does it. Steam's own controller layout acts as a keyboard and mouse in Desktop Mode, unless Steam starts LunaONE.

## Install on a Linux PC

```sh
chmod +x LunaONE-V2.1-Linux-x86_64.AppImage
./LunaONE-V2.1-Linux-x86_64.AppImage
```

It needs an Intel or AMD 64-bit processor, a desktop (X11, or Wayland with XWayland) and a distribution from 2023 or later: SteamOS 3.5+, Ubuntu 24.04+, Linux Mint 22+, Debian 12+, and current Fedora, Arch, Bazzite or openSUSE Tumbleweed. Ubuntu 22.04 is too old (its HarfBuzz lacks a function GTK needs). Alpine uses musl and has its own archive on ARM64.

If the system cannot mount AppImages (`fusermount` is missing, or inside a container), run it with `--appimage-extract-and-run`.

## Updates

**Settings › About › Check for updates** downloads the new AppImage, checks its SHA-256, puts it in the place of the old one **under the same file name**, and starts it. The entry in Steam keeps working. The folder must be writable. Your sign-in and settings are in `~/.local/share/LunaONE` and stay as they are.

## What was tested

Checked on SteamOS 3.8's own libraries, as a normal user, in a virtual machine without a graphics chip:
- the library and its covers, sign-in and settings at 1280 × 800, full screen in Gaming Mode and in a window otherwise;
- a virtual copy of Steam's Xbox controller, in the menus;
- replacing the AppImage by an update, and leaving LunaONE when Steam asks;
- a system without certificates, where the AppImage uses its own.

**Not tried yet: a real Steam Deck, and a game.** Reports are welcome in [issue #12](https://github.com/kazar-root/LunaONE/issues/12).

## What is inside

- LunaONE's GTK 3 application, the same as the source build's: [DESKTOP.md](DESKTOP.md) describes its library, controls, keyboard and mouse.
- GTK 3 and the libraries it needs, libcurl, OpenSSL, an FFmpeg cut down to H.264 decoding, and SDL2 for sound and controllers. Their licenses are in the AppImage, in `usr/share/doc`.
- The C library, graphics drivers, X11, sound and fonts come from the system. `scripts/appimage/system-libraries.txt` lists them.

The processor decodes the video. LunaONE starts in X11 mode (XWayland on a Wayland desktop) because games that capture the mouse need it; `GDK_BACKEND=wayland` changes that.

## Build it

On Debian 12 x86_64, with a `deb-src` line in `/etc/apt/sources.list`:

```sh
apt install build-essential cmake ninja-build meson pkg-config nasm ca-certificates dpkg-dev patchelf \
  squashfs-tools desktop-file-utils file imagemagick curl libgtk-3-dev libssl-dev libnghttp2-dev zlib1g-dev \
  libjpeg-dev libasound2-dev libpulse-dev libpipewire-0.3-dev libudev-dev libdbus-1-dev libusb-1.0-0-dev
scripts/appimage/build.sh /tmp/lunaone-appimage dist
```

The script builds FFmpeg, curl and GDK-Pixbuf from Debian's sources and SDL2 from `third_party/sdl2`, then LunaONE, runs the tests, and assembles the AppImage with the [type 2 runtime](https://github.com/AppImage/type2-runtime), whose SHA-256 it checks.
