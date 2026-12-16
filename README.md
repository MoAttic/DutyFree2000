<p align="center">
  <a href="https://ko-fi.com/moalawi">
    <img src="https://img.shields.io/badge/Support%20me%20on%20Ko--fi-f57873?style=for-the-badge&logo=ko-fi&logoColor=white" alt="Support me on Ko-fi">
  </a>
</p>

<p align="center">
  <img src="assets/dutyfree2000-title.png" alt="DutyFree2000" width="420"><br>
  <sup>Free font by <a href="https://chequered.ink/">Chequered Ink</a></sup>
</p>

DutyFree2000 is a game preservation and modernization project for *TimeSplitters* (PS2), restored from the [*TimeSplitters* decompilation effort](https://github.com/MoAttic/TimeSplittersDecomp).

> No game content is included. Supply your own legally acquired *TimeSplitters* disc copy.

> [!WARNING]
> **Early Testing (Unstable):** DutyFree2000 is in early testing (`v0.1.0-unstable.*`). Decompilation, recompilation cleanup, and native shims are still underway, so expect bugs, incomplete features, and breaking changes.

## Highlights

- **Platforms**: **Linux**, **Windows**, and **Android**.
- **Features**:
  - Widescreen support
  - Custom resolution and render scale
  - Keyboard, mouse, and gamepad support
  - Rebindable controls
  - Multi-edition disc support (USA v2.00, USA v1.10, Europe)
  - ISO, BIN, and CHD disc image support
  - Standalone installers and portable archives
  - In-game Options menus
  - Native PS2 memory card format support
  - Experimental mod support (`mods/`)

## Install

### Standard (Guided Setup)

1. Download the setup installer for **Linux**, **Windows**, or **Android** from [Releases](https://github.com/MoAttic/DutyFree2000/releases).
2. Run the setup installer and select your *TimeSplitters* disc copy to extract game assets and install DutyFree2000.
3. Launch DutyFree2000 and configure settings in the in-game **Options** menu.

### Portable (Manual Archive)

1. Download the portable archive (`.zip` for **Windows** or `.tar.gz` for **Linux**) from [Releases](https://github.com/MoAttic/DutyFree2000/releases).
2. Extract it to any writable folder and keep `portable.txt` beside the binary so `settings.json` and `memcards/` stay in that folder.
3. Copy your legally acquired *TimeSplitters* `disc.bin` and boot ELF (`SLUS_200.90` or `SLES_500.78`) into the folder and launch `dutyfree2000`.

For project milestones, see [ROADMAP.md](ROADMAP.md).

## License

[GPL-3.0-or-later](LICENSE)
