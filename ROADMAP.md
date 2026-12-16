# Roadmap

```mermaid
flowchart LR
    P1["Phase 1: Decompilation, Recompilation Cleanup, and Native Shims"] --> P2["Phase 2: 1.0 Native Port"]
    P2 --> N["Client/Server Rollback Netcode"]
    P2 --> S["Hardware Shim Removal: Phases 3 and 4"]
    P2 --> C["Clean Code and 60 FPS Performance"]
    P2 --> M["Quake 3 Sandboxed Modding"]
```

| Milestone | Release | Status | Scope |
| --- | --- | --- | --- |
| Phase 1: Decompilation, Recompilation Cleanup, and Native Shims | 0.1-unstable | In Progress | Simultaneous matching decompilation across USA v2.00, USA v1.10, and Europe in [TimeSplittersDecomp](https://github.com/MoAttic/TimeSplittersDecomp), recompilation cleanup, PS2 hardware shims (EE, VU, GS, SPU2, CD, IOP), and Linux, Windows, and Android installers |
| Phase 2: 1.0 Native Port | 1.0 | Planned | 100% matching decompilation of all three regional disc editions feeding a clean 64-bit native port with widescreen, custom resolution, rebindable controls, gamepad support, PS2 memory card saves, and mod overrides |
| Client/Server Rollback Netcode | 1.1+ | Planned | Listen and dedicated servers, input prediction, rollback, and in-game server browser |
| Hardware Shim Removal: Phase 3 | 1.1+ | Planned | Rendering, HUD, menus, and effects on native renderer passes |
| Hardware Shim Removal: Phase 4 | 1.1+ | Planned | Simulation tick, frame clock, and audio mixing off PS2 timing |
| Clean Code and 60 FPS Performance | 1.1+ | Planned | Typed native references in place of guest casts and 1080p at 60 FPS on modest hardware |
| Quake 3 Sandboxed Modding | 1.1+ | Planned | Layered pack filesystem, declarative registries, and mod code in a sandboxed VM |
