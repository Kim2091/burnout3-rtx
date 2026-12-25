# Burnout 3 RTX

Burnout 3: Takedown, path traced, with remade textures, cars, streets and landscapes.

Path traced look for the native PC port of Burnout 3: Takedown ([burnout3-native](https://github.com/u0rhs/burnout3-native)), rendered with Remix Plus.

**You need your own copy of the game** (PlayStation 2, NTSC-U, SLUS-21050). No disc image, no game program and no original texture is in here.

> **Unofficial fan project, free of charge.** Not made, approved, sponsored or supported by Electronic Arts, Criterion Games, Sony or NVIDIA, and not connected with any of them. Please read the [legal notice](#legal-notice) before you use it.

| | |
|---|---|
| ![A coast road at low sun](pictures/coast.jpg) | ![The golden temple in Asia](pictures/temple.jpg) |
| ![A crash on the Riviera](pictures/riviera.jpg) | ![A car in the air](pictures/crash.jpg) |

Pictures from the running game.

## What is in it
| Files | Content |
|---|---|
| `textures` | Remade materials for streets, buildings, signs and cars' surroundings |
| `world` | Ground, distant landscape, trees, hedges, street props, flags, and `rtx.conf` with the look and settings |
| `tracks` | The same per track, for all 18 tracks, with lamps in the tunnels |
| `rooms` | Rooms behind the shop windows |
| `cars` | 107 remodelled vehicles: cars, trucks, buses, trams and trains |

## Installing
You need:
- Windows 10 or 11, or Linux
- a graphics card that can ray trace, better with more than 8 GB of memory (see [Performance](#performance))
- about 35 GB of free space
- a disc image (.iso, .bin or .chd) made from your own disc

1. Download `Burnout3-RTX-windows.exe` or `Burnout3-RTX-linux` and start it. (Windows warns about an unknown publisher: choose "More info", "Run anyway". On Linux allow the file to run first: `chmod +x Burnout3-RTX-linux`.)
2. Choose your disc image and a folder, then **Install**. It downloads about 15 GB; if the connection breaks, start again and it goes on where it was.
3. **Play**. The very first start prepares the graphics for a few minutes.

The setup program gets the game program from the release page of [burnout3-native](https://github.com/u0rhs/burnout3-native); it is not part of this release. A few pictures for the effects are made from your disc on your own PC.

**F4** switches between the new look and the game's own models and textures while you play. **F2** hides or shows the race display. **Alt+X** opens the Remix menu.

You can start the setup program again later to look for updates. Saves are in the folder `saves` of the installation.

## Performance
Measured on 25 December 2026 with an RTX 5080 (16 GB) and a Ryzen 9 9950X3D under Linux (Proton). Settings: 2560x1440 with DLSS Performance (1280x720 inside) and Ray Reconstruction, Medium preset, V-Sync off, no frame generation. A test camera stood at 20 places on each map for a few seconds each. Races with traffic and crashes can be slower. We have not measured other graphics cards.

| Map (the game's folder) | Average fps | Slowest place, fps | Longest p95 frame time, ms |
|---|---:|---:|---:|
| US C1 | 146 | 136 | 8.2 |
| US C2 | 140 | 130 | 8.5 |
| US C3 | 130 | 118 | 9.6 |
| US M1 | 134 | 119 | 13.9 |
| US P1 | 138 | 117 | 9.8 |
| US P2 | 142 | 123 | 9.2 |
| EU C1 | 146 | 128 | 9.3 |
| EU C2 | 149 | 130 | 9.2 |
| EU C3 | 148 | 130 | 8.7 |
| EU C4 | 150 | 136 | 8.2 |
| EU M1 | 143 | 121 | 10.4 |
| EU M2 | 148 | 137 | 8.1 |
| EU P1 | 142 | 131 | 9.8 |
| EU P2 | 144 | 126 | 11.2 |
| Asia C1 | 153 | 126 | 9.2 |
| Asia C2 | 151 | 134 | 8.6 |
| Asia C3 | 138 | 128 | 8.8 |
| Asia M1 | 130 | 107 | 11.2 |

- **What the new look costs:** about 9 %. On 12 maps the average was 141 fps with the remade assets and 155 fps with the game's own models and textures, both path traced.
- **Graphics memory:** the heaviest map (US P2) needs about 6.3 GB for the game alone. When other programs leave less than that, the frame rate collapses. On an 8 GB card close browsers and other games first, and turn DLSS or the resolution down.
- **Loading:** the first time a map is loaded, its new look can appear 5 to 20 seconds after the race has started.

## Building it yourself
Nobody has to: the setup program downloads finished files. For those who want to change something:

`renderer/` holds the source of `b3render.dll` (the path traced renderer) and of the setup program. It is burnout3-native 1.5.2 (commit `927bea39372108609978805dd7fd2bffc8db23cc`) with our changes, cut down to the files these two programs need. The game's own code is not in it.

```
cd renderer
tools/native/build_win_cross.py --out build --llvm-mingw <llvm-mingw> --msys2 <folder with mingw64/> --remix --renderer-only
LLVM_MINGW=<llvm-mingw> MSYS2=<folder with mingw64/> tools/setup_build.sh build-setup windows
tools/setup_build_linux.sh build-setup
```

Both run on Linux. [renderer/docs/remix-backend.md](renderer/docs/remix-backend.md) tells how the renderer works, which options it has and which packages the build needs.

## How it was made
Textures: Patina recipes. Adverts and posters: our own drawings of invented products. Lettering: typefaces of the Google Fonts collection (SIL Open Font License, Apache License). Trees: [TreeSong](https://kim2091.github.io/TreeSong/) and our own scripts.

## Use of AI
This project was made with a lot of help from AI tools. An AI coding assistant wrote most of the renderer and setup program changes, and most of the scripts and recipes that the textures, models and maps are built from. A person directed the work, chose the look and approved the results.

The textures come from procedural recipes and drawings made by code, not from an AI image generator, and they are not AI upscales of the game's textures.

## Legal notice
This notice is not legal advice.

**Unofficial.** Burnout 3 RTX is a non-commercial project made by fans. It is not affiliated with, endorsed by, sponsored by or supported by Electronic Arts Inc., Criterion Games, Sony Interactive Entertainment, NVIDIA Corporation or any other company named here. Please do not ask them for support.

**Trademarks and rights in the game.** "Burnout", "Burnout 3: Takedown" and all related names, logos, characters and designs belong to their respective owners. "PlayStation" is a trademark of Sony Interactive Entertainment. "NVIDIA", "RTX" and "DLSS" are trademarks of NVIDIA Corporation. They are used here only to say what this project works with. We claim no rights in the game or in any of these names.

**You need your own copy.** This project contains no disc image, no program or program code of the game, and no texture, sound, music or film copied from it. The remade models follow the shapes of the game: the vehicles were remodelled starting from its models, the roads follow its roads, and some walls around shop windows are its walls with openings cut into them. The project does nothing without a copy of the game that you own. Whether you may make and use an image of your own disc depends on the law where you live; finding that out is up to you. Please do not ask for or share game files here: such posts are removed. We do not support illegal copies.

**Other people's software.** The setup program downloads the game port [burnout3-native](https://github.com/u0rhs/burnout3-native) from the release page of its authors. That is a separate project with its own terms. We do not host it, and we are not responsible for it. The packages here also contain third-party libraries under their own licences; the texts are in the folder `LICENSES` of each installation and in `numos`. This software uses NVIDIA RTX technology.

**Licence.**
- *Renderer and setup program:* based on burnout3-native, whose own code is under the MIT licence. The files `LICENSE` and `LICENSING.md` in `renderer/` say what it covers and what it does not.
- *Remade textures, models and maps:* no licence is granted. They were made for this project, but they follow a game that belongs to others, and we cannot give away rights that are not ours. As far as rights in our own work are concerned, we do not object to private, non-commercial use together with your own copy of the game. Do not sell them, do not put them into paid products, and do not upload them elsewhere.

**No money.** This project is free. If you paid for it, you were cheated.

**No warranty.** Everything here is provided "as is" and "as available", without warranty of any kind, express or implied, including the warranties of merchantability, fitness for a particular purpose, title and non-infringement. You use it at your own risk. To the extent the law allows, the authors and contributors are not liable for any claim, damage or other liability, such as lost data or saves, damaged hardware, or loss of access to a service, that comes from this project or its use. Where the law does not allow such a limit, it applies as far as it is allowed.

**Flashing lights.** The game shows fast motion, flashes and bright lights. People with photosensitive epilepsy should be careful.

**For rights holders.** We respect your rights. If something here should not be here, please open an issue in this repository or use GitHub's contact form for rights holders, and say what it is. We will look at it promptly and take it down where that is justified.
