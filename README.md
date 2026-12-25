# Burnout 3 RTX

Full path tracing and remade assets for *Burnout 3: Takedown* on PC, built for [burnout3-native](https://github.com/u0rhs/burnout3-native) and rendered with Remix Plus.

[Download Latest Release](https://github.com/Kim2091/burnout3-rtx/releases/latest) · [What's Included](#whats-included) · [Installation](#installation) · [Performance](#performance) · [Legal Notice](#legal-notice)

> [!IMPORTANT]
> **You need your own copy of the game** (PlayStation 2, NTSC-U, `SLUS-21050`) as a disc image (`.iso`, `.bin`, or `.chd`). No disc image, game executable, or original game asset is included here.
>
> **Unofficial, free fan project.** Not made, approved, sponsored, or supported by Electronic Arts, Criterion Games, Sony, or NVIDIA, and not affiliated with any of them. Please read the [Legal Notice](#legal-notice) before using.

<table>
  <tr>
    <td align="center">
      <img src="pictures/coast.jpg" alt="Coastal road at low sun" />
      <br /><sub><i>Coastal road at low sun</i></sub>
    </td>
    <td align="center">
      <img src="pictures/temple.jpg" alt="Golden Temple in Asia" />
      <br /><sub><i>Golden Temple in Asia</i></sub>
    </td>
  </tr>
  <tr>
    <td align="center">
      <img src="pictures/riviera.jpg" alt="Wrecked traffic on the Riviera" />
      <br /><sub><i>Wrecked traffic on the Riviera</i></sub>
    </td>
    <td align="center">
      <img src="pictures/crash.jpg" alt="Mid-air crash on a hillside bend" />
      <br /><sub><i>Mid-air crash on a hillside bend</i></sub>
    </td>
  </tr>
</table>

*All screenshots captured directly in-game.*

## What's Included

Every package below is downloaded automatically by the installer:

| Package | Contents |
|---|---|
| `textures` | Remade materials for roads, buildings, signs, and track surroundings |
| `world` | Ground surfaces, distant landscapes, trees, hedges, street props, flags, and `rtx.conf` lighting and graphics settings |
| `tracks` | Per-track geometry and lighting across all 18 tracks, including tunnel lamps |
| `rooms` | Interior rooms visible behind shop windows |
| `cars` | 107 remodeled vehicles: cars, trucks, buses, trams, and trains |

## Installation

### Requirements
- **OS:** Windows 10 or 11, or Linux
- **GPU:** Ray-tracing-capable graphics card (more than 8 GB VRAM recommended; see [Performance](#performance))
- **Storage:** About 35 GB of free disk space
- **Game copy:** A disc image (`.iso`, `.bin`, or `.chd`) made from your own PS2 NTSC-U (`SLUS-21050`) disc

### Steps
1. Download **`Burnout3-RTX-windows.exe`** or **`Burnout3-RTX-linux`** from the [Latest Release](https://github.com/Kim2091/burnout3-rtx/releases/latest) and run it.
   - **Windows:** SmartScreen may warn about an unknown publisher. Choose **More info**, then **Run anyway**.
   - **Linux:** Allow the file to run first: `chmod +x Burnout3-RTX-linux`
2. Choose your disc image and an install folder, then click **Install**.
   - The installer downloads about 15 GB. If your connection drops, start it again to resume where it left off.
3. Click **Play**. The very first launch takes a few minutes to compile shaders and prepare graphics.

> [!NOTE]
> - **Separate game port:** The installer downloads the native PC port from [burnout3-native](https://github.com/u0rhs/burnout3-native)'s release page; it is not hosted here. A small number of effect textures are generated locally from your disc image on your own PC.
> - **Updates & saves:** Run the installer again anytime to check for updates. Save files are stored in the `saves` folder inside your installation.

### In-Game Controls

| Key | Action |
|---|---|
| <kbd>F4</kbd> | Toggle between remade assets and original game models and textures (both path traced) |
| <kbd>F2</kbd> | Show or hide the HUD (race display) |
| <kbd>Alt</kbd>+<kbd>X</kbd> | Open the RTX Remix menu |

## Performance

**Reference test system:** RTX 5080 (16 GB) + Ryzen 9 9950X3D on Linux (Proton), measured on 25 December 2026.  
**Settings:** 2560x1440, DLSS Performance (1280x720 internal), Ray Reconstruction on, Medium preset, V-Sync off, no Frame Generation.

- **Frame rate:** **130 to 153 fps** average across all 18 tracks (measured with a stationary camera across 20 spots per track for a few seconds each; active races with traffic and crashes can run slower). Other graphics cards have not been benchmarked yet.
- **Cost of remade assets:** About **9%**. Across 12 tested tracks, the average was **141 fps** with remade assets vs. **155 fps** with the original models and textures (both path traced).
- **VRAM usage:** The heaviest track (`US P2`) needs about **6.3 GB** for the game alone. If other running apps leave less free VRAM than that, frame rates collapse. On 8 GB cards, close browsers and other games first, and turn down DLSS or resolution.
- **First-load streaming:** The first time a track loads, its remade look can take **5 to 20 seconds** to appear after the race starts.

<details>
<summary>Full 18-track benchmark table (RTX 5080, 1440p DLSS Performance)</summary>

| Track (game folder) | Average fps | Slowest spot (fps) | Worst p95 frame time (ms) |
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

</details>

## How It Was Made

- **Textures:** Procedural Patina recipes.
- **Adverts & posters:** Original artwork of fictional brands and products.
- **Lettering:** Typefaces from the Google Fonts collection (SIL Open Font License and Apache License).
- **Trees:** [TreeSong](https://kim2091.github.io/TreeSong/) and custom scripts.

### Use of AI
This project is AI-assisted. AI tools helped write the renderer, the installer, and the scripts and recipes used to build the textures, models, and maps, with significant guidance and oversight by the repository author.

The textures come from procedural recipes and code-generated artwork, not from an AI image generator, and they are not AI upscales of the original game's textures.

## Building from Source

Players do not need to build anything: the installer downloads prebuilt files automatically.

<details>
<summary>Developer build instructions (Linux)</summary>

`renderer/` holds the source for `b3render.dll` (the path-traced renderer) and the installer. It is based on `burnout3-native` 1.5.2 (commit `927bea39372108609978805dd7fd2bffc8db23cc`) with our changes, trimmed to only the files those two programs need. None of the game's own code is included.

```bash
cd renderer
tools/native/build_win_cross.py --out build --llvm-mingw <llvm-mingw> --msys2 <folder with mingw64/> --remix --renderer-only
LLVM_MINGW=<llvm-mingw> MSYS2=<folder with mingw64/> tools/setup_build.sh build-setup windows
tools/setup_build_linux.sh build-setup
```

Both build scripts run on Linux. See [renderer/docs/remix-backend.md](renderer/docs/remix-backend.md) for how the renderer works, available options, and required build packages.

</details>

## Legal Notice

*This notice is not legal advice.*

- **Unofficial project:** Burnout 3 RTX is a free, non-commercial fan project. It is not affiliated with, endorsed by, sponsored by, or supported by Electronic Arts Inc., Criterion Games, Sony Interactive Entertainment, NVIDIA Corporation, or any other company named here. Please do not contact them for support.
- **Trademarks & game rights:** "Burnout", "Burnout 3: Takedown", and all related names, logos, characters, and designs belong to their respective owners. "PlayStation" is a trademark of Sony Interactive Entertainment. "NVIDIA", "RTX", and "DLSS" are trademarks of NVIDIA Corporation. They are used here only to describe what this project works with; we claim no rights in the game or any of these names.
- **Own copy required:** This project contains no disc image, no game executable or game code, and no texture, sound, music, or video copied from the game. The remade models follow the shapes of the game: vehicles were remodeled starting from its models, roads follow its roads, and some walls around shop windows are its walls with openings cut into them. The project does nothing without a copy of the game that you own. Whether you may make and use an image of your own disc depends on local law and is up to you to verify. Please do not ask for or share game files here; such posts will be removed. We do not support illegal copies.
- **Third-party software:** The installer downloads [burnout3-native](https://github.com/u0rhs/burnout3-native) from its authors' release page. That is a separate project with its own terms; we do not host it and are not responsible for it. The packages here also contain third-party libraries under their own licenses, with license texts in the `LICENSES` folder of each installation and in `numos`. This software uses NVIDIA RTX technology.
- **Licensing:**
  - *Renderer & installer:* Based on `burnout3-native`, whose own code is under the MIT license. See [`renderer/LICENSE`](renderer/LICENSE) and [`renderer/LICENSING.md`](renderer/LICENSING.md) for what it covers and what it does not.
  - *Remade textures, models, and maps:* No license is granted. They were made for this project, but they follow a game that belongs to others, and we cannot give away rights that are not ours. As far as rights in our own work are concerned, we do not object to private, non-commercial use alongside your own copy of the game. Do not sell them, include them in paid products, or re-upload them elsewhere.
- **Free of charge:** This project is free. If you paid for it, you were scammed.
- **No warranty:** Everything here is provided "as is" and "as available", without warranty of any kind, express or implied, including the warranties of merchantability, fitness for a particular purpose, title, and non-infringement. You use it at your own risk. To the extent the law allows, the authors and contributors are not liable for any claim, damage, or other liability (such as lost data or saves, damaged hardware, or loss of access to a service) arising from this project or its use. Where the law does not allow such a limit, it applies as far as allowed.
- **Photosensitivity warning:** This game shows fast motion, flashes, and bright lights. People with photosensitive epilepsy should use caution.
- **For rights holders:** We respect your rights. If something here should not be here, please open an issue in this repository or use GitHub's contact form for rights holders and identify what it is. We will review it promptly and take it down where justified.
