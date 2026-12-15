# Roadmap

```mermaid
flowchart LR
    P1["Phase 1: Recompilation and Installers (In Progress)"] --> P2["Phase 2: Exact Matching and 1.0 Native Port"]
    P2 --> N["Client/Server Rollback Netcode"]
    P2 --> S["Hardware Shim Removal"]
    P2 --> C["Clean Code and Performance"]
    P2 --> M["Quake 3 Style Sandboxed Mods"]
```

| Track | Goal | Status |
| --- | --- | --- |
| Phase 1: Recompilation and Installers | Playable recomp across USA v2.00, USA v1.10, and Europe with standalone Windows, Linux, and Android installers | In Progress |
| Phase 2: Exact Matching and 1.0 Native Port | 100% matching decompilation in [TimeSplittersDecomp](https://github.com/MoAttic/TimeSplittersDecomp) and verified 64-bit native game core | Planned |
| Client/Server Rollback Netcode | Authoritative listen and dedicated servers with deterministic snapshots, prediction, and in-game lobbies | Post-1.0 |
| Hardware Shim Removal | Replace EE, VU, GS, SPU2, CD, and IOP translation shims with direct native subsystems | Post-1.0 |
| Clean Code and Performance | Idiomatic native C++ and sustained 60 FPS frame pacing on desktop, handheld, and Android | Post-1.0 |
| Quake 3 Style Sandboxed Mods | Layered virtual filesystem and isolated mod VM syscall boundary selectable in-game | Post-1.0 |
