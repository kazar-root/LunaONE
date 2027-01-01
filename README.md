<p align="center">
  <img width="300" alt="LunaONE logo" src="app/resources/LunaONEIcon.png" />
</p>

<h1 align="center">LunaONE V2.1</h1>

<p align="center">
  <strong>Amazon Luna as a native app, on almost any device with an internet connection.</strong><br>
  macOS · Windows · Linux · Steam Deck · FreeBSD · iPhone &amp; iPad · Android · Google TV · PlayStation Portal · KNULLI handhelds
</p>

<p align="center">
  <a href="https://github.com/kazar-root/LunaONE/releases/latest"><img alt="Download V2.1" src="https://img.shields.io/badge/download-V2.1-7c4dff"></a>
  <a href="LICENSE"><img alt="License: GPL-3.0" src="https://img.shields.io/badge/license-GPL--3.0-5b3fd6"></a>
</p>

<p align="center">
  <img src="docs/images/v2-google-tv-library.jpg" width="92%" alt="The LunaONE V2.0 library on Google TV, with section tabs, large game covers and a starry background">
</p>

> [!IMPORTANT]
> **Unofficial project.** LunaONE is an independent, open-source client. It is not affiliated with, endorsed by or sponsored by Amazon. You sign in with your own Amazon account and play the games your Luna plan includes.

## What is LunaONE?

LunaONE plays your **Amazon Luna** games in a real app instead of a web browser. Sign in once with an Amazon code, browse the catalog, and press Play. Scan the QR code with another device, or open the Amazon link and copy the code directly on a computer or mobile device.

Play the way you like:
- **a controller**: Xbox, PlayStation, Nintendo or 8BitDo, over USB or Bluetooth;
- **a keyboard and a mouse**: real keys in the PC games that accept them, a controller in the others;
- **a touch screen**, with a virtual gamepad you can move, resize and hide.

## Download

**[Get LunaONE V2.1](https://github.com/kazar-root/LunaONE/releases/tag/V2.1)** for every device below.

| Device | File |
| --- | --- |
| Mac (Apple Silicon and Intel, macOS 13+) | `LunaONE-V2.1-macOS-universal.zip` |
| Windows 10/11 | `LunaONE-V2.1-Windows-x64.zip` or `LunaONE-V2.1-Windows-arm64.zip` |
| **Steam Deck** and Linux PCs (Intel/AMD 64-bit) | `LunaONE-V2.1-Linux-x86_64.AppImage`, see [docs/STEAMDECK.md](docs/STEAMDECK.md) |
| Linux (ARM64, Alpine) | `LunaONE-V2.1-Linux-Alpine-arm64.tar.gz` |
| FreeBSD 14.4+ and 15 | `LunaONE-V2.1-FreeBSD-amd64.tar.gz` or `LunaONE-V2.1-FreeBSD-aarch64.tar.gz` |
| Android 8+ phones and tablets, Google TV | `LunaONE-V2.1-GoogleDevices-Android-GoogleTV.apk` |
| PlayStation Portal (Android edition for the Portal) | `LunaONE-V2.1-Android-PSPortal.apk`, see [docs/PLAYSTATION.md](docs/PLAYSTATION.md) |
| iPhone and iPad (iOS 17+) | `LunaONE-V2.1-iOS-unsigned.ipa`, installed with AltStore or Sideloadly |
| Linux handhelds: Anbernic with KNULLI, ROCKNIX and others (aarch64) | `LunaONE-V2.1-KNULLI-aarch64.zip`, see [docs/KNULLI.md](docs/KNULLI.md) |

The release page explains how to install each one. Once installed, **Settings › About › Check for updates** keeps LunaONE up to date.

**Nintendo Switch and Switch 2** versions are available from the [LunaNX repository](https://github.com/kazar-root/LunaNX).

## New in V2.1

**A smoother interface on handhelds, and a stream that adapts on modest Android devices.** Full list in [CHANGELOG.md](CHANGELOG.md).

- **The interface on the GPU** (Anbernic, ROCKNIX and other Linux handhelds). The library is now drawn by the handheld's graphics chip through SDL (OpenGL ES) instead of pixel by pixel by the processor. On a Powkiddy RGB30 (RK3566), a frame went from 113–215 ms to about 6.6 ms: the library runs at 60 FPS, with the same look and animations. **Settings › Advanced settings › Interface › Interface on the GPU** (on by default) switches back to the processor, which LunaONE also does by itself when the GPU path is not available. Thank you to **Kronos256**. Details in [docs/KNULLI.md](docs/KNULLI.md#interface-on-the-gpu-v21).
- **Android: a video engine that fits the device.** LunaONE measures what the H.264 decoder can sustain and keeps the automatic quality within it. It lowers the bitrate when the decoder falls behind, restarts a stalled decoder in a safer mode, and remembers devices that struggled. On a Xiaomi Mi A3, the delay no longer builds up until the picture freezes. **Settings › Advanced settings › Video optimization › Video engine**: **Automatic** (default), **Performance** or **Compatibility** (at most 720p at 30 FPS, for old Qualcomm and MediaTek chips). Details in [docs/ANDROID.md](docs/ANDROID.md#video-engine-and-decoder-recovery-v21).
- **Memory that stays flat.** The interface's pictures are kept in bounded caches on every platform, the one drawn longest ago going first, so a long browse of the library no longer makes memory grow. **Settings › Advanced settings › Interface › Artwork cache** sets their size: **Automatic** (from the device's memory), 24, 48, 64, 96 or 128 MB. Android also gives the pictures back when a game starts or the system asks for memory.
- **Quicker navigation with a controller.** A direction held repeats after 250 ms, then every 60 ms. On handhelds, a press on a still screen is answered at once, and the settings file is no longer read on every frame.
- **Maximum quality mode** now lowers its bitrate request when the network delay keeps growing, instead of holding the ceiling.
- **A PlayStation Portal edition.** `LunaONE-V2.1-Android-PSPortal.apk` is the Android app set up for the Portal's 8-inch 1080p screen and built-in controls: landscape only, PlayStation button names (✕ ○ □ △, L1/R1) from the first screen, no on-screen controller, and updates from its own file. It works on a PS Portal that can install Android apps (a Portal as sold cannot) and on any Android 8+ device. It has not been tried on a real Portal yet. There is no PS5 version. Details in [docs/PLAYSTATION.md](docs/PLAYSTATION.md).
- **Steam Deck.** `LunaONE-V2.1-Linux-x86_64.AppImage` is one file to add to Steam, with nothing to install: full screen in Gaming Mode, the Deck's controls, touch screen and updates from LunaONE itself. It also runs on recent Linux PCs (Ubuntu 24.04, Debian 12 or newer). Requested by X-static. It has not been tried on a real Steam Deck yet. Details in [docs/STEAMDECK.md](docs/STEAMDECK.md).
- **The app icons** keep the purple LunaONE logo on every system; inside the app, the night logo of V2.0 stays.

Thank you to **Kronos256** for the idea of this update for Powkiddy handhelds.

## New in V2.0.3

- **Mainly for iPhone and iPad:** tap **Cancel game launch** while a game is preparing. Confirm with **Yes** to cancel the Luna request or end the session being started and return to the library. The button disappears when gameplay begins.

## New in V2.0.2

- **Local multiplayer:** up to four connected gamepads have separate player slots on Windows, macOS, Linux, FreeBSD, Android, Google TV, iPhone, iPad and KNULLI, for games that support local multiplayer. Connect each controller using the device's system settings.
- **Android and Google TV:** the Cancel Game Launch confirmation stays available even if the first game image arrives while it is open. Confirming closes the game and returns to the library.

## New in V2.0.1

After creating a sign-in code, open the Amazon link directly and use **Copy code** on Windows, macOS, Linux, FreeBSD, Android and iOS. The same Amazon QR code stays visible for sign-in from another device.

## New in V2.0

**A new look, the same on every platform**, from the design proposed by [DarkevilPT](https://github.com/DarkevilPT):

- **One library for Mac, Windows, Linux, FreeBSD, iPhone, iPad, Android, Google TV and Anbernic handhelds.** The sections sit in a bar at the top (**LB / RB** to switch), search and settings beside them, then a wall of large covers on a starry night sky. At the bottom right, **Ⓐ Play · Ⓧ Search · Ⓨ Settings**, each one tapped or clicked too. No more lines of hints: the screen stays light.
- **LunaONE branding** uses the purple artwork on launchers, the Google TV banner and the KNULLI Ports entry. The sign-in and loading screens use the dark V2.0 artwork.
- **Buttons by their printed letter in the menus.** On a Nintendo controller or an Anbernic handheld, where A and B (and X and Y) sit the other way round from an Xbox or Luna controller, the button marked **A** now confirms and **B** goes back in LunaONE's menus and dialogs, without **Swap A/B**. In game, buttons still go by their place, as before.
- **Settings in categories**: General, Controller, Advanced settings, Account and About. **Back** on a Google TV remote, or **Esc** on a keyboard, closes them.
- **Controller without sticks** (**Settings › Controller**): **A/B/X/Y for right stick** makes the four buttons push the right stick toward their place (Select + a button sends the real button), next to **D-pad for left stick** and the Select combos of V1.8.
- **A simpler sign-in**: on Mac, iPhone, iPad, Android and Google TV the account's country is chosen from the device's region, and all 14 countries show at once.
- **Automatic video settings**: 1080p at 30 FPS, the most stable choice (720p at 30 FPS on small screens such as Anbernic handhelds). 60 FPS, 1440p and 2160p stay available in **Settings › Advanced settings**.
- **Android and Google TV** now use the same library and settings as the other platforms. **Quit LunaONE** closes the app from **Settings › General**.
- **Smoother sound after a Wi-Fi hiccup**: after a long stall, the sound goes straight back to live instead of crackling.

The shortcuts of V1.x are unchanged: **View + Menu** for the purple keyboard (held 5 seconds, it leaves the game), **LB + RB + View** for the stream's info, and the Select combos below.

Thank you to **DarkevilPT** for this design, proposed in [a fork of LunaONE](https://github.com/DarkevilPT/LunaONE), which pushed me to give LunaONE a new interface.

## New in V1.8

Shortcuts for controllers and handhelds without sticks, as in NxNow, on every platform: Mac, Windows, Linux, FreeBSD, iPhone, iPad, Android, Google TV and Anbernic handhelds. Three new rows in **Settings › Controller › Buttons and sticks**, off by default; each works in game only, and **Select** pressed alone still reaches the game.

- **Select + A / B / X / Y: the right stick.** Hold **Select** and press the top, bottom, left or right button: the right stick is pushed that way (the top button up, the bottom one down). Two buttons side by side make a diagonal. **Select** only has to be down when you press the button: it then stays the stick until you let it go. It moves the camera on a retro pad or an Anbernic handheld.
- **Select + L1 / R1: L3 / R3.** Hold **Select** and press **L1** or **R1** to click the left or right stick.
- **Select + D-pad: the D-pad.** While **D-pad as left stick** is on, hold **Select** and press the D-pad to send the real D-pad, for a menu or a map.

**Select** is **View** on an Xbox controller, **Share** (**Create**) on PlayStation, **−** on Nintendo and **SELECT** on Anbernic handhelds. A quick press of **Select** alone goes to the game when it is let go; held longer than 0.4 seconds, or with another button, it goes as it is. **Select + Start** stays LunaONE's keyboard (held 5 seconds, leave the game), and **LB + RB + Select** its info.

**Swap A/B and Swap X/Y in the menus too.** LunaONE's library and settings already followed **Swap A/B**; **Swap X/Y** now also swaps **Y** (search) and **X** (space) there, as in the purple keyboard.

The same shortcuts arrive on Nintendo Switch and Switch 2 in [LunaNX 4.4.0](https://github.com/kazar-root/LunaNX/releases/tag/v4.4.0), with **−** as Select.

## New in V1.7

- **The same shortcuts everywhere, on a controller or the virtual gamepad.** During a game:
  - **View + Menu** pressed briefly (**Share + Options** on PlayStation, **− and +** on Nintendo, **SELECT + START** on Anbernic handhelds) opens or closes the purple on-screen keyboard. It replaces LB + LT + RB + RT.
  - **View + Menu held for 5 seconds** leaves the game. It replaces L3 + R3 + RB.
  - **LB + RB + View** (**L1 + R1 + Share** on PlayStation, **L + R + −** on Nintendo, **L1 + R1 + SELECT** on Anbernic handhelds) shows or hides the stream's info: resolution, FPS, bitrate, Wi-Fi and battery.

  The game does not receive these buttons while they are held together. On the virtual gamepad, **ABC** still opens the keyboard. On Anbernic handhelds, MENU still leaves the game at once; on a keyboard, Space + Esc and Ctrl + Alt + Shift + Q still leave.
- **Retro controllers too.** Start and Select now work the same way on controllers without sticks, such as USB or Bluetooth retro pads (SNES- or NES-style, arcade sticks) that the system does not know: on Windows, Linux, FreeBSD and Anbernic handhelds, LunaONE gives them a standard layout (the D-pad, the four face buttons, L and R, Select and Start). On Android and Google TV, pads that send numbered buttons, or a Back key for Select, work the same way, and Select no longer leaves the game. PlayStation controllers already used **Share + Options** (**Create + Options** on a DualSense) everywhere.
- **Search with the purple keyboard.** In the library, **View + Menu** (or the search's **Keyboard** button) opens the search with the keyboard of the game, at the bottom of the screen. The D-pad or the left stick picks the letters, **A** types, **B** deletes, **Menu** searches and **View** closes. The games found are then chosen straight away with the controller. On Mac, Windows, Linux, FreeBSD, iPhone, iPad, Google TV and Anbernic handhelds; a real keyboard still types in the field.

The same shortcuts, and the same keyboard for the search, arrive on Nintendo Switch and Switch 2 in [LunaNX 4.3.0](https://github.com/kazar-root/LunaNX/releases/tag/v4.3.0): **+ and −** for the keyboard (held 5 seconds, they leave the game), **L + R + −** for the info.

## New in V1.6

- **The on-screen keyboard can be resized, moved and made see-through.** The purple keyboard (**LB + LT + RB + RT** in game) now has, beside its line of text, **−** and **+** for its size (40 % to 100 %) and **−** and **+** for its opacity (20 % to 100 %): the game shows through it, and the letters of the keys stay readable. With the controller, **LB** / **RB** change its opacity and **LT** / **RT** its size (each pressed alone). Hold a finger, or the mouse button, for 3 seconds on its line of text or its edge, and it follows to wherever you want it on the screen. Its size, opacity and place are kept, and **Settings › Controller** offers them too (**On-screen keyboard position › Default** puts it back at the bottom).
- **Symbols, and more ways to close it.** **L3** or the **@#&** key shows two pages of symbols and accented letters (the digits stay); **ABC** brings the letters back. **View** closes the keyboard, **Menu** still sends Enter and closes it. Fingers type as soon as they land, the nearest key when one lands between two, with several fingers at once. On a computer, a click types too, and a game that captures the mouse lets it go while the keyboard is open.
- **A new editor for the virtual gamepad** (iPhone, iPad, Android, touch-screen PCs). Holding the gamepad button opens a clearer card: a slider with − and + for the size of the whole gamepad (or of the selected control), another for its opacity, Reset or Hide, and Done. The card itself can be made smaller or fainter (**This window**), and moved: hold it for 3 seconds. The selected control has a purple halo.

The same keyboard arrives on Nintendo Switch and Switch 2 in [LunaNX 4.2.0](https://github.com/kazar-root/LunaNX/releases/tag/v4.2.0), with a finger on the console's screen.

## Screenshots

<table>
  <tr>
    <td colspan="2"><img src="docs/images/freebsd-indiana-jones.jpg" alt="Indiana Jones and the Great Circle streaming in 1080p at 60 FPS in a LunaONE window, over the library"></td>
  </tr>
  <tr>
    <td colspan="2" align="center"><sub>Indiana Jones and the Great Circle in 1080p at 60 FPS, over the LunaONE library (FreeBSD desktop).</sub></td>
  </tr>
  <tr>
    <td colspan="2"><img src="docs/images/iphone-fallout4-keyboard.jpg" alt="Fallout 4 on iPhone: the character's name typed with the on-screen keyboard over the game"></td>
  </tr>
  <tr>
    <td colspan="2" align="center"><sub><b>New in V1.3: the on-screen keyboard.</b> Type a name or any text in a game, so games like Fallout 4 can now be played from start to finish (Fallout 4 on iPhone).</sub></td>
  </tr>
  <tr>
    <td width="50%"><img src="docs/images/iphone-library.jpg" alt="The library on iPhone: the Top 10 with large covers"></td>
    <td width="50%"><img src="docs/images/iphone-search.jpg" alt="Searching the Luna catalog on iPhone"></td>
  </tr>
  <tr>
    <td align="center"><sub><b>Library</b>: Top 10, Continue playing, All games, ten at a time.</sub></td>
    <td align="center"><sub><b>Search</b> through the whole Luna catalog.</sub></td>
  </tr>
  <tr>
    <td><img src="docs/images/iphone-landscape-gamepad.jpg" alt="A racing game on an iPhone held on its side, with the virtual gamepad"></td>
    <td><img src="docs/images/iphone-launch-gamepad.jpg" alt="A game launching on iPhone, with the virtual gamepad already in place"></td>
  </tr>
  <tr>
    <td align="center"><sub><b>Virtual gamepad</b> over a racing game on iPhone.</sub></td>
    <td align="center"><sub><b>Launch</b>: the virtual gamepad is ready before the picture.</sub></td>
  </tr>
  <tr>
    <td><img src="docs/images/android-auto-wrc.jpg" alt="WRC Generations launching on the screen of a car with Android Auto"></td>
    <td><img src="docs/images/sign-in.jpg" alt="The sign-in screen: account country and the three sign-in steps"></td>
  </tr>
  <tr>
    <td align="center"><sub><b>Android</b>, even on a car's screen.</sub></td>
    <td align="center"><sub><b>Sign-in</b> with a QR code, no password typed.</sub></td>
  </tr>
</table>

## Controls

| Action | Controller | Keyboard and mouse |
| --- | --- | --- |
| Move | Left stick, D-pad | Arrows, or ZQSD (WASD on a QWERTY keyboard) |
| Camera | Right stick | Mouse, after a click in the picture |
| A · B · X · Y | A · B · X · Y | Space · Esc or Backspace · X · Y |
| Menu · View | Menu · View | Enter · Tab |
| LB · RB · LT · RT | LB · RB · LT · RT | A · E (Q · E in QWERTY) · 1 · 3, or right click · left click |
| On-screen keyboard | View + Menu, pressed briefly | — |
| Stream info (FPS, bitrate, Wi-Fi, battery) | LB + RB + View | — |
| Leave the game | View + Menu held 5 seconds | Space + Esc |

This table is the keyboard and mouse **as a controller**. **Settings › Controller › Keyboard in game** is on **Automatic**: games that accept a keyboard and mouse get real keys and the mouse instead, and the others get this table. **As a controller** or **Keyboard and mouse** forces one way for every game.

### On-screen keyboard in games

Press **View + Menu** together briefly (Share + Options on PlayStation, − and + on Nintendo, SELECT + START on Anbernic handhelds) during a game. A keyboard in your language (AZERTY in French, QWERTZ in German…) appears over the game, and what you type reaches the game as real key presses:

| Button | Action |
| --- | --- |
| D-pad or left stick | Move between the keys |
| A | Type the selected key |
| B | Delete |
| X | Space |
| Y | Shift (capital letters, and the second page of symbols) |
| L3 | Symbols and accented letters, then the letters again (or the **@#&** / **ABC** key) |
| LB / RB | Less / more opaque (pressed alone) |
| LT / RT | Smaller / larger (pressed alone) |
| Menu | Enter, and close the keyboard |
| View, or View + Menu | Close the keyboard |

With a finger or the mouse, tap the keys directly. Beside the line of text, **−** and **+** change the keyboard's size (left) and opacity (right). Hold the line of text or the edge of the keyboard for 3 seconds: a purple bar fills, then the keyboard follows your finger or the mouse. It stays where you leave it.

On a touch screen, tap the small **ABC** button next to the virtual gamepad's show/hide button to open or close the keyboard. In **Settings › Controller**:
- **On-screen keyboard size**, **On-screen keyboard opacity** and **On-screen keyboard position** are the ones you chose in game; **Default** puts the keyboard back at the bottom, centred;
- **On-screen keyboard button** hides ABC entirely: View + Menu still opens and closes the keyboard (ABC's own opacity is set in the virtual gamepad's editor);
- **On-screen keyboard** turns the keyboard off.

### Virtual gamepad on touch screens

On a phone, a tablet or a touch-screen PC, a virtual gamepad appears over the game.
- **Show or hide it:** tap the small gamepad button at the top of the screen. **Settings › Controller › Controller button opacity** fades that button, down to 0 % (out of sight, but a tap at its place still works).
- **Customize it:** hold that button for a moment to open the editor. Drag a control to move it (it gets a purple halo), pinch it or use the **Size** slider to resize it, and tap **Hide** on what you do not need (a stick, the D-pad…). A, B, X and Y move, resize and hide one by one. Holding ABC opens the editor too, and both buttons at the top can be moved and resized there; select one to set its opacity with the **Opacity** slider. With nothing selected, the sliders set the whole gamepad's size (20 % to 140 %) and opacity (5 % to 100 %). The editor's card has its own small − and + (**This window**) to make it smaller or fainter, and moves when held for 3 seconds. Tap **Done** to keep your layout, or **Reset** to bring the original back. Portrait and landscape keep their own layouts.
- **Settings › Controller** sets its size and opacity, or turns it off. A real controller takes over as soon as it is connected.

## Streaming resolution and FPS settings

I've added support for 60 FPS and the option to select 2K (1440p) and 4K (2160p) in anticipation of future developments on Amazon Luna's side, when these options become officially available.

Depending on your Luna subscription and the time of day you play, 60 FPS may work perfectly fine. However, if you want the most stable experience under all conditions and want to avoid frame skipping issues, switch to 30 FPS.

**Recommendation:**
- **30 FPS:** recommended for maximum stability and compatibility.
- **60 FPS:** available for users who want smoother gameplay. Performance may vary depending on your subscription and playing conditions.
- **1440p (2K) and 2160p (4K):** available as resolution options, anticipating future Amazon Luna support.

If you experience frame skipping, switching to 30 FPS is the recommended workaround. Change it in **Settings › Advanced settings › Frame rate** (and **Resolution**).

## Features

- **1080p at 60 FPS**, or 30 FPS for maximum stability, with quality profiles from *Low* (weak Wi-Fi) to *Ultra* (wired), or fully automatic. 1440p (2K) and 2160p (4K) can already be selected for when Luna offers them (see [Streaming resolution and FPS settings](#streaming-resolution-and-fps-settings)).
- **The whole Luna catalog**: Top 10, Continue playing, All games and search. Games outside your plan are clearly marked.
- **Sign-in without a password**: scan the QR code and confirm on Amazon's own page.
- **Your controller's button names**, with swap A/B, swap X/Y and invert Y.
- **One-click updates** checked against GitHub's SHA-256.
- **11 languages**: English, French, German, Spanish, Italian, Portuguese, Russian, Chinese, Polish, Dutch and Swedish.
- **Private**: no LunaONE server, no telemetry. Your sign-in stays on your device.

## FAQ

**Do I need a Luna subscription?** Yes. LunaONE only replaces the browser: you play the games your Amazon Luna plan includes.

**Does it work without a controller?** Yes: with the keyboard and mouse on a computer, or with the virtual gamepad on a phone, a tablet or a touch-screen PC.

**Is it safe?** LunaONE never sees your password: you confirm a code on Amazon's website. The source code is open; see [Privacy](#privacy).

**Where do I report a problem?** [Open an issue](https://github.com/kazar-root/LunaONE/issues) with your device and what happened. The `runtime.log` file in LunaONE's data folder helps; remove personal details first.

## Privacy

Your Amazon sign-in, settings and logs stay in LunaONE's private folder on your device; **Sign out** removes them. LunaONE talks only to Amazon, to Luna's streaming servers, and to GitHub for updates.

## For developers

How it works, the source layout and build instructions are in [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md). Platform notes: [desktop](docs/DESKTOP.md) · [Android](docs/ANDROID.md) · [iPhone and iPad](docs/IPADOS.md) · [KNULLI](docs/KNULLI.md).

## License and credits

LunaONE is created by **KazaR-RooT** and released under the [GPL-3.0](LICENSE). It grew out of **[LunaNX](https://github.com/kazar-root/LunaNX)**, the Amazon Luna client for the Nintendo Switch.

Thanks to **DarkevilPT** for the design of V2.0, to **Kronos256** for the idea of V2.1 for Powkiddy handhelds and for the idea of the **Video optimization** settings (deblocking filter and low latency mode), which greatly improve performance on some Anbernic handhelds, and for reporting the keyboard, mouse, Windows and bitrate issues fixed in V1.4. Third-party components keep their own licenses: see [NOTICE](NOTICE) and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). Game artwork belongs to its rights holders.

<p align="center"><sub>LunaONE is not affiliated with, endorsed by or sponsored by Amazon or Amazon Luna.</sub></p>
