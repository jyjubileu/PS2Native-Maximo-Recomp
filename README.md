<div align="center">

# :t-rex: Maximo Rex
### PS2Native recompilation research for *Maximo vs. Army of Zin*

**Native Windows research build · PAL `SLES_517.59`**

![Version: 1.0](https://img.shields.io/badge/version-1.0-orange)
![Platform: Windows](https://img.shields.io/badge/platform-Windows-blue)
![License: GPL-3.0-or-later](https://img.shields.io/badge/license-GPL--3.0--or--later-green)
![Gameplay: Early testing](https://img.shields.io/badge/gameplay-early%20testing-yellow)

A source-only engineering project focused on PS2 execution accuracy, graphics correctness,
performance, reproducibility and widescreen gameplay.

**[Download](#-download-rex-native-launcher) · [Compatibility](#-compatibility) · [Build](#-build-and-test) · [Engineering](#-engineering-history) · [Support](#-support-development)**

</div>

---

## 📸 Gameplay gallery

### Widescreen village gameplay (16:9)

![Maximo Rex running in widescreen at the village](docs/images/maximo-rex-widescreen.webp)

### Level transition — *Into the Fire* (4:3)

![Maximo Rex entering the Into the Fire level](docs/images/maximo-rex-level-transition.webp)

*Screenshots captured from local test builds. On-screen FPS/monitor readings are snapshots, not performance guarantees. Game content and trademarks belong to their respective rights holders.*

## ⬇️ Download: ReX Native launcher

**[MaximoRex 1.0 — latest release](https://github.com/jyjubileu/PS2Native-Maximo-Recomp/releases/latest)**

<a href="https://recomplauncher.com/game/ps2native-maximo-recomp"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

Two ways to play, with the same game, saves and settings: our own launcher (below), or [RecompLauncher](https://recomplauncher.com/game/ps2native-maximo-recomp), which installs, sets up and starts the game for you.

1. Download `MaximoRex-1.0.0-Windows-x64.zip` and extract it to a folder of your own. Updating from an older version? Copy the new files over the old folder and use **Repair** on the Play page: it rebuilds the game and keeps your saves.
2. Run `MaximoReX-Native.exe`, point it to **your own PAL disc image** (`SLES_517.59`) and click **Install**.
3. The installer downloads the build tools (llvm-mingw and CMake, ~234 MiB, SHA-256 checked, cancel and resume supported) and compiles the native game on your PC. Then press **Play**.

The launcher is a native window (SDL3 + RmlUi) in six languages (Portuguese, English, Spanish, French, German and Italian). It installs and plays the game, edits the main settings and supports keyboard, mouse and controller. The executable is unsigned, so Windows SmartScreen may warn on first run. **The game is not included.**

## ✨ Current highlights

- **1.0:** a Mods page, everything off by default: random enemies from every world with five miniature bosses, a sword-shaped HUD, the first Maximo's sword enchantments (imported from your own European disc of *Ghosts to Glory*) and a debug menu with free camera, level select and model room. Also Xbox or PlayStation button prompts, HUD size, scenes without black bars, and fixes for dynamic lighting, HD textures and the camera.
- **0.9.0:** a new renderer, from PCSX2. Optional dynamic lighting with lamp light, shadows, fog, particles, bounced light, water reflections and depth of field, one slider each (off by default). Save, load and exit in the pause menu, boss health bars in the middle of a 16:9 screen, HD texture packs in the F1 menu too, and 16:9 at twice the resolution from the first start.
- **0.8.5:** the game's menus fill a 16:9 screen with their original art, Portuguese as a sixth game language (bring the fan translation's `.xdelta`; it is not included), save messages that talk about the PC, EXIT GAME in the main menu, and fixes for the modern camera, the transformation's lighting and the inventory cursor.
- **0.8.1:** works with RecompLauncher (one-click setup from your ISO, settings on the game's page, saves backup), and the download is now a `.zip`.
- **0.8.0:** keyboard and mouse like a PC game's, an F1 menu that looks and sounds like the game's OPTIONS, a modern camera that comes closer at walls, optional dynamic lighting with new shadows, a cleaner picture, and a launcher that plays your own music and lets you replace its art.
- **0.7.0:** left stick with DualShock 2 diagonals, mouse in the game's menus, 4:3 videos and in-engine cutscenes in 16:9 without stretching, title menu and inventory in 4:3 with bars or your own art, optional modern camera, PCSX2 HD texture packs, GTAO, fewer hitches on rebuilds, and the F1 menu in six languages synced with the launcher.
- **ReX Native launcher:** guided install from your own ISO, settings, six languages, light package with downloaded build tools.
- **Base 4 runtime:** modern boot, HUD anchored for 16:9, charged-ability ring, optional SSAO with ReX Temporal filtering, and the Fluidez EE Live corrections (C1–C3).
- **Evolution E1–E5f (experimental):** EE interpreter ranges, SPU2 delivery queues, texture replacement compatible with PCSX2 texture packs, and EE Live upgrade-path fixes.

- **VU1 timing fix:** corrects integer-register backup expiration and branch behavior shared by PS2Native's VU1 execution paths.
- **Visible terrain correction:** the large brown polygon observed in the rainy village no longer appears in the validated comparison scenes.
- **Aspect-ratio profiles:** 4:3 and an optional 16:9 profile using a separately supplied widescreen PNACH.
- **Higher internal resolution:** 4× rendering demonstrated in local Direct3D 12 tests.
- **Reproducible research:** source, synthetic regression tests, build scripts and engineering reports are tracked separately from game assets.

> [!IMPORTANT]
> **The game is not included.** Full-game compatibility, long-term performance, saves and every level have **not** been validated.

## 🎮 Compatibility

| Area | Current evidence | Status |
|:--|:--|:--|
| PAL 4:3 gameplay | Scripted village scenes and local manual gameplay | ✅ Observed |
| Widescreen 16:9 | Scripted village scenes and local manual gameplay | ✅ Observed |
| Terrain/color fix | PCSX2 differential comparisons, including 28 corrected vertex colors and 840 values in 30 packets | ✅ Validated in test scene |
| 4× internal resolution | Fresh D3D12/DXC test captures and local manual test | ✅ Observed |
| Level transitions | One manual 4:3 transition into *Into the Fire* reported; dedicated automated transition check pending | 🟡 Partial |
| Audio | Running; brief buffer underruns observed in a widescreen test log | 🟡 Needs polish |
| Full playthrough, other regions | Not established | ⚪ Untested |
| Performance | 60 FPS observed in manual screenshots; controlled 4:3 headless AOT frame time increased 17.7% in a Stage 4 test | 🟡 Work in progress |

Fresh builds also reproduced 62 frames per aspect ratio using local checkpoints and eight reference captures byte-for-byte. The disc-only 4:3 cold run reached title, new game and the opening cinematic. These tests do **not** establish complete game compatibility.

See [Stage 4 validation](docs/maximo-rex/stage-4-vi-branch-timing.md) and [publication audit](docs/maximo-rex/publication-audit.md).

## 🛠️ Build and test

**Prerequisites:** C++20-capable Clang toolchain, CMake 3.20+, Ninja, Python 3.11+; SDL2 for the desktop window and wgpu-native for the GPU renderer and higher internal resolutions. Node.js supports optional Wasm tests. See [pinned dependencies and licenses](docs/maximo-rex/dependencies.md).

Supply your **own legitimate PAL disc image**. For 16:9, separately supply a compatible PNACH containing the `Widescreen 16:9` section.

```powershell
# Run synthetic VU1 regression checks
python scripts/check_vi_branch.py

# Generate 4:3 native runner from your own PAL disc image
python scripts/build_maximo.py --profile 4x3 --disc "D:\local\maximo-pal.iso"

# Generate optional widescreen runner
python scripts/build_maximo.py --profile 16x9 --disc "D:\local\maximo-pal.iso" --pnach "D:\local\SLES-51759_86E533E0.pnach" --section "Widescreen 16:9"
```

Generated game-specific material stays under ignored local directories. For detailed Windows build and run instructions, read [docs/maximo-rex/build.md](docs/maximo-rex/build.md).

## 🔬 Engineering history

| Stage | Investigation | Result |
|---|---|---|
| [1](docs/maximo-rex/stage-1-renderer-baseline.md) | Renderer and baseline | Reproduced the terrain artifact |
| [2](docs/maximo-rex/stage-2-vertex-color.md) | Vertex-color divergence | Traced the bad color upstream of the GPU |
| [3](docs/maximo-rex/stage-3-vif-vu-timing.md) | DMA1, VIF1 and VU1 timing | Identified VI branch-backup lifetime issue |
| [4](docs/maximo-rex/stage-4-vi-branch-timing.md) | Correct VU1 timing | Fixed branch behavior and validated the terrain scene |

Later stages (Base 3 and Base 4: aspect ratio, modern boot, anchored HUD, image clarity, SSAO, Fluidez; Evolution E1–E5f; the 0.7.0, 0.8.0 and 0.8.5 runtimes) were merged into `main`. Since 0.9.0 the runtime is a newer ps2-native-recomp with the Maximo Rex changes on top; the earlier code stays in the history and the tags. The ReX Native launcher lives in [`launcher/`](launcher/LEIA-ME.md); each launcher version has a `launcher-*` tag.

**Code provenance:** [upstream revision and project history](docs/maximo-rex/provenance.md).  
**Current release:** [`launcher-native-v1.0.0`](https://github.com/jyjubileu/PS2Native-Maximo-Recomp/releases/tag/launcher-native-v1.0.0).

## ❤️ Support development

Maximo Rex is an independent, unofficial research effort. Contributions help support engineering time, testing, compatibility work and documentation.

If you enjoy this project and would like to support its development, consider making a donation. **Every contribution is appreciated!**

| Method | Donation link |
|:--|:--|
| **Ko-fi** — international | [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support-FF5E5B?logo=ko-fi&logoColor=white)](https://ko-fi.com/jubiyatogami) |
| **LivePix (Pix / Brazil 🇧🇷)** | [![Support on LivePix](https://img.shields.io/badge/LivePix-Pix-32BCAD?logo=pix&logoColor=white)](https://livepix.gg/jyjubileu) |

The same links are in the launcher's **Support** button.

**All donations are optional.** Donations do not buy access to the game, game files, private builds containing copyrighted content, or promised features. The project does not distribute commercial assets. Details: [support setup](docs/maximo-rex/support.md).

## 🙏 Credits and legal notes

- **PS2Native:** [exoteric33](https://github.com/exoteric33/ps2-native-recomp) and contributors.
- **ps2-web-recomp:** [Samir Nuri](https://github.com/snuri00/ps2-web-recomp).
- **PCSX2:** the renderer in [`pcsx2-gs`](pcsx2-gs) comes from [PCSX2](https://github.com/PCSX2/pcsx2) (GPL-3.0-or-later). PCSX2 is also the reference for comparative testing.
- **Maximo vs. Army of Zin:** original game, graphics, audio, characters and trademarks belong to their respective rights holders.

Since 0.9.0 this repository is under the [GNU General Public License, version 3 or later](LICENSE), because it contains part of PCSX2. See [NOTICE.txt](NOTICE.txt) for the parts by others and their licenses. Versions up to 0.8.5 were published under the MIT license, whose text is in [LICENSE-MIT.txt](LICENSE-MIT.txt). It distributes **no ISO, BIOS, commercial executable, proprietary game assets, generated commercial code, memory card, save or built game runner**. The project is unaffiliated with and is not endorsed by the original game's publishers or developers.
