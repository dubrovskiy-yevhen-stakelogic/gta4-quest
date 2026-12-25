# Grand Theft Auto IV VR for Quest

> **GTA IV VR for Quest is a free, non-commercial mod by Yevhen Dubrovskyi.**
> Forks and modified versions must credit the original author and link to
> https://github.com/dubrovskiy-yevhen-stakelogic/gta4-quest, and must not be sold, paywalled or used to collect
> donations. See [License](#license).

> **Check your game before you start.** This build targets the USA Xbox 360
> disc and its matching Title Update 8. The PC game, Complete Edition and
> Episodes from Liberty City discs are unsupported.

Version `0.1.1 alpha` · [Changes and known issues](CHANGELOG.md)

Explore Liberty City in standalone VR on Meta Quest 3 and Quest 3S. Look
around on foot, aim with your hands and take the wheel in first person.
The game runs on the headset without a PC or Quest Link.

## Requirements

- Meta Quest 3 or Quest 3S and two Touch controllers.
- Two files of your own, both for the Xbox 360 USA version:
  - the GTA IV disc image (`.iso`, 7.8 GB);
  - Title Update 8, version `0.0.8.5`, media ID `6AC07221`, as one package
    named `TU_1A581VI_000000K000000.0000000000205`.
- About 9 GB free in the headset besides these two files.

The mod contains neither file and does not download them.

## Install with VR Mods Hub

1. Install [VR Mods Hub](https://github.com/dubrovskiy-yevhen-stakelogic/vr-mods-hub/releases)
   0.2.0 or newer in the headset. Copy your two files to the headset, for example to
   **Downloads**.
2. Open the Hub, select **GTA IV VR**, download it and confirm the Android
   installation.
3. Press **Play** in the Hub. If the headset is not connected to the Hub yet,
   the Hub first opens its one-time connection setup (**Wireless debugging**
   and a pairing code). On its first start GTA IV VR asks for your files.
   Select the disc image, then Title Update 8. Each file is checked; compare
   a rejected file with the [supported files](BUILDING.md#supported-files).
4. Press **Install game** and keep the app open for a few minutes. The game
   then starts in VR. Your own files stay where they are; you can delete them
   from the headset now.

The Hub also starts the performance helper before each launch. The game needs
it for a steady 72 Hz picture.

If the system file picker is unavailable, put the files in
`Android/data/io.github.gta4.quest/files/install/` as `disc.iso` and
`TU_1A581VI_000000K000000.0000000000205`, then press the same buttons.

## Install from a PC

You can also install without the Hub.

1. Clone this repository, or select **Code > Download ZIP** and unpack it.
2. Turn on Developer Mode and connect the headset with a USB-C data cable.
3. Run **INSTALL.bat** (Windows) or `./INSTALL.sh` (Linux, macOS; needs `adb`,
   `curl` and `unzip`).

The installer

- downloads the app from this repository's release and checks its SHA-256. If
  you [built the app yourself](BUILDING.md), it takes your build;
- asks for your disc image and Title Update 8 and checks both;
- installs the app, sends the files and unpacks the game in the headset;
- starts the performance helper and the game.

To update, get the new version of this repository and run the same file again.
The Hub and this installer use the same app, so you can switch between them and
keep your saves. Run **GPU_BOOST.bat** (or
`./INSTALL.sh --boost-only`) after a headset restart when you start the game
without the Hub.

**RESET_VR_SETTINGS.bat** returns the VR menu to its first-start values.
**COLLECT_REPORT.bat** saves a ZIP for a problem report on your desktop: the
app's log and settings, no saves and no game files. It sends nothing.

For updates keep the installed app and its data. Removing it deletes its
private files, including saves. Developer builds with another package name
keep their own saves.

## Features

- Head-tracked stereo rendering at 72 Hz with Application SpaceWarp.
- Motion controls, arm IK and a first-person camera on foot and in vehicles.
- Grab the steering wheel with one or both hands, or use the stick.
- Open and close car doors with your hand, climb ladders hand over hand.
- Swim with arm strokes, dive, and pull yourself out of the water.
- Holsters on the body, a help window and a map on the wrist.
- In-headset VR settings for the camera, controls, HUD and graphics.

## Controls

| Action | Touch controller |
| --- | --- |
| Move or steer | Left stick |
| Turn | Right stick |
| Aim or brake | Left trigger |
| Fire or accelerate | Right trigger |
| Enter or leave a car | Y |
| Grab the wheel | Grip near the rim |
| Phone | Tap X, on foot and in a vehicle |
| In the phone | Right stick moves, A selects, B goes back |
| Radio | Right stick left or right in a vehicle |
| Headlights | Hold X in a vehicle |
| Accept or pick up (LB in the game's hints) | Hold X on foot |
| Swim | Arm strokes, or the left stick |
| Take hold of a ladder, ledge or car door | Grip near it |
| Pause | Tap the left Menu button |
| VR settings | Hold the left Menu button for one second |

## Source kit

[Building from source](BUILDING.md) covers the Windows build, the private
inputs needed for compilation and the Hub integration. Players only need
the release and their own game files.

## License

Copyright (c) 2026 Yevhen Dubrovskyi. GTA IV VR for Quest is distributed under the
[GTA IV VR for Quest Non-Commercial License](LICENSE). In short:

- You may use, modify and share it, and your own versions of it, for free.
- Every copy, fork, modified version, post, video or community page that
  shares or promotes it must credit **Yevhen Dubrovskyi** and link to
  https://github.com/dubrovskiy-yevhen-stakelogic/gta4-quest.
- No commercial use: no selling, no paid or early-access builds, no Patreon,
  Boosty or similar tiers, and no donations collected for this mod or for any
  version based on it.

Commercial use requires written permission from the author.

Third-party components keep their own licenses, see [NOTICE.md](NOTICE.md) and
the licenses alongside third-party files. Code inherited from Liberty Recompiled
and LibertyRecompAndroid stays under the GNU GPL v3 ([COPYING](COPYING)). The
game, its code and assets, and signing keys are not included in this source kit.
This project is not affiliated with Rockstar Games or Take-Two Interactive.
