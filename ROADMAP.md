# Roadmap

```mermaid
flowchart LR
    P1["Phase 1: Decompilation, Recompilation Cleanup, and Native Shims (First light)"] --> W["Hor plus Widescreen and Stabilized FPS"]
    W --> SF["Stable First Light (current priority)"]
    SF --> P2["Phase 2: 1.0 Native Port"]
    P2 --> N["Client/Server Rollback Netcode"]
    P2 --> S["Hardware Shim Removal: Phases 3 and 4"]
    P2 --> C["Clean Code and 60 FPS Performance"]
    P2 --> M["Quake 3 Sandboxed Modding"]
```

- Phase 1: Decompilation, Recompilation Cleanup, and Native Shims (0.1-unstable, in progress). Simultaneous matching decompilation across USA v2.00, USA v1.10, and Europe in [TimeSplittersDecomp](https://github.com/MoAttic/TimeSplittersDecomp), recompilation cleanup, PS2 hardware shims (EE, VU, GS, SPU2, CD, IOP), and Linux, Windows, and Android installers.
- First light (Phase 1 port foundation). An authentic disc copy boots over the PS2 hardware shims, renders the first visible picture, and takes basic input.
- Hor plus widescreen and stabilized FPS (in progress). Widescreen that widens the view with the output aspect, a rational tick clock, smooth audio pacing, and pose interpolation.
- Stable first light (current priority). Strictly after widescreen and stabilized FPS. Checked in frame time floors prove hitch free startup and steady gameplay.
- Phase 2: 1.0 Native Port (1.0, planned). 100% matching decompilation of all three regional disc editions feeding a clean 64-bit native port with widescreen, custom resolution, rebindable controls, gamepad support, PS2 memory card saves, and mod overrides.
- Client/Server Rollback Netcode (1.1+, planned). Listen and dedicated servers, input prediction, rollback, and in-game server browser.
- Hardware Shim Removal, Phase 3 (1.1+, planned). Rendering, HUD, menus, and effects on native renderer passes.
- Hardware Shim Removal, Phase 4 (1.1+, planned). Simulation tick, frame clock, and audio mixing off PS2 timing.
- Clean Code and 60 FPS Performance (1.1+, planned). Typed native references in place of guest casts and 1080p at 60 FPS on modest hardware.
- Quake 3 Sandboxed Modding (1.1+, planned). Layered pack filesystem, declarative registries, and mod code in a sandboxed VM.
