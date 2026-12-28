# Roadmap

```mermaid
flowchart LR
    P1["Decompilation, Recompilation Cleanup, and Native Shims (First light)"] --> T["Display Timing Off and Native Mouse Look"]
    T --> W["Hor plus Widescreen and Stabilized FPS"]
    W --> SF["Stable First Light (current priority)"]
    SF --> P2["1.0 Native Port (Port Gate 2)"]
    P2 --> N["Client/Server Rollback Netcode"]
    P2 --> S["Hardware Shim Removal: Phases 3 to 6"]
    P2 --> C["Clean Code and 60 FPS Performance"]
    P2 --> M["Quake 3 Sandboxed Modding"]
```

Phase numbers are those of [CakeUnbake](https://github.com/MoAttic/CakeUnbake/blob/main/docs/Phases.md).

- Decompilation, Recompilation Cleanup, and Native Shims (0.1-unstable, in progress). Simultaneous matching decompilation across USA v2.00, USA v1.10, and Europe in [TimeSplittersDecomp](https://github.com/MoAttic/TimeSplittersDecomp), recompilation cleanup, PS2 hardware shims (EE, VU, GS, SPU2, CD, IOP), and Linux, Windows, and Android installers.
- First light (after Port Gate 1). An authentic disc copy boots over the PS2 hardware shims, renders the first visible picture, and takes basic input.
- Display timing off and native mouse look (done). The tick clock starts picture and sound instead of the guest vblank, and the mouse turns the view directly instead of through an emulated stick.
- Hor plus widescreen and stabilized FPS (in progress). Widescreen that widens the view with the output aspect, a rational tick clock, smooth audio pacing, and pose interpolation.
- Stable first light (current priority). Strictly after display timing, mouse look, widescreen and stabilized FPS. Checked in frame time floors prove hitch free startup and steady gameplay.
- 1.0 Native Port (1.0, planned, Port Gate 2). 100% matching decompilation of all three regional disc editions feeding a clean 64-bit native port with widescreen, custom resolution, rebindable controls, gamepad support, PS2 memory card saves, and mod overrides.
- Client/Server Rollback Netcode (1.1+, planned). Listen and dedicated servers, input prediction, rollback, and in-game server browser.
- Hardware Shim Removal, Phase 3 (1.1+, planned). Rendering, HUD, menus, and effects on native renderer passes.
- Hardware Shim Removal, Phase 4 (1.1+, planned). Guest threads, guest scheduler, and SPU2 audio shims deleted.
- Hardware Shim Removal, Phases 5 and 6 (1.1+, planned). Disc, memory card, and controller shims deleted, then `shim/` itself.
- Clean Code and 60 FPS Performance (1.1+, planned). Typed native references in place of guest casts and 1080p at 60 FPS on modest hardware.
- Quake 3 Sandboxed Modding (1.1+, planned). Layered pack filesystem, declarative registries, and mod code in a sandboxed VM.
