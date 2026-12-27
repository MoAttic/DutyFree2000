# Hardware shim removal plan

Phases 3 and 4 move off PS2 hardware shims in vertical slices, each proven by telemetry before removing its guest path.

## Where the time goes today

- The EE program runs through the R5900 interpreter (`code/game/g_r5900_interp.cpp`), with promoted native functions
  taking over one at a time.
- The GS decodes on its own raster thread, fed by the bounded queue of `shim/gs/gs_queue.h`. A full queue, one
  field, blocks the guest. `FINISH` and `SIGNAL` reach it as `INTC` 0.
- Each primitive becomes a GPU draw in a list. The present thread replays the lists on the MoTech GL device and shows
  the field. Guest memory stays the texture and transfer memory.
- Audio is mixed per guest field and pulled through a jitter buffer.

## Telemetry

The `diag_telemetry_fields` option ends a run after N fields. It prints one `telemetry:` line for the first 600 fields
and one for the steady state. Each line holds the worst, p99 and p50 of CPU time, render time, frame interval and GPU
time. It also counts hitches above 1.5 field periods and catch up bursts. A last line counts audio underruns.
`frame_timing_test` proves the report on fake clocks and no test boots a disc.

## Phase 3: native renderer, world and UI

- Renderer registry in `code/renderer`: textures and materials are registered once by content. Draws are submitted
  every frame. A store MUST grow with use and MUST NOT have a fixed count.
- GS seam: a native draw sits in the guest packet stream by id. It draws in order with guest draws, and a replayed
  frame draws it again. Built: a write of the draw id to register 0x7e (`R_NATIVE_DRAW`, by `gs_native_packet`)
  rasterizes the quads in `shim/gs/gs_native.cpp`. A released id draws nothing. `tests/gs_native_test.cpp`.
- Presentation: `sys::fit_output` places the displayed frame. By itself the Render Scale follows its height. Desktop
  uses GL 3.3 or ES 3.0 and Android EGL with ES 3. Filter and brightness are GPU parameters. The menu draws over it.
- World: guest records are read once into native records, then drawn as native meshes. Each record type moves alone
  and is checked against the guest picture. Built, the mesh seam:
  - `register_mesh` takes `Vertex` (x, y, z, u, v, r, g, b, a) and an optional index list. Equal content gives one
    `MeshHandle` by hash and byte compare. No fixed count.
  - `submit_mesh` takes a `MeshDraw` (model and view projection, cull mode) and shares the id counter of
    `submit_quads`, so `release_draws_before` frees both. Matrices are row major for row vectors, as
    `sys::view_from_pose` writes them, with clip depth 0 at near to w at far.
  - The `R_NATIVE_DRAW` write clips at the near plane, culls and interpolates UV and color perspective correct. It
    tests and writes the GS Z buffer, where larger is nearer. Scissor, texture and Opaque, Alpha, Add apply.
  - `tests/world_mesh_test.cpp` proves it, with poses from `sys_interp.h`.
- World texels, built: a guest texture level and its `CLUT` decode once into a linear 0xAABBGGRR record.
  `register_texture` takes it, so equal content shares one `TextureHandle`.
  - The cache in `shim/gs/gs_draw.cpp` keys on format, base, size, alpha rules and a `CLUT` hash, with no fixed count.
  - Each 8 KB GS page has a write stamp. `gs_px_write` sets it, so `BITBLTBUF` and `HWREG` moves do. Each draw stamps its
    frame and depth pages first, so a write or render to texture lifts again. A draw never samples its own target.
  - `tests/gs_texel_lift_test.cpp` proves parity, reuse, invalidation, growth.
- UI: menus, fonts and HUD submit native quads in top left design space. Built for Options Menu and FPS counter:
  - `MenuRenderer` draws via `ui::QuadSink`. `renderer::NativeQuadSink` (`code/renderer/r_ui.h`) registers font and
    prompt atlases once, clips quads to the panel, and submits ordered runs with `submit_quads`.
  - `renderer::build_overlay` returns `sys::OverlayFrame` (`code/sys/sys_overlay.h`). The MoTech device draws it
    and caches textures. `tests/native_ui_test.cpp` proves layout and panel clipping.
- GPU proofs: `gs_picture_test` reads GS draws back as guest bytes from the MoTech soft device. `gpu_gl_test` holds the GL
  device to a faked backend. `gpu_sizes_rates_test` feeds odd sizes and rates to a recording fake.
  `gpu_cost_test` checks the report numbers of the GPU cost.

## Phase 4: native simulation tick and audio

- Tick clock, built: `sys::TickClock` (`code/sys/sys_time.h`) never sees wall time. It keeps an exact rate, 60000
  ticks per 1001 s in the USA and 50 per 1 s in PAL. `sys::VblankClock` wraps it for the guest kernel.
- Simulation step, built: one engine tick is one guest field, fed by one MoTech command per player
  (`shim/boot/game_sim.h`). `sim_tier` picks a tier, `net_mode` a match in it and `g_ragdoll`
  the bodies. `g_ragdoll` is 1, the rest 0.
- Bodies, built: `g_ragdoll` blends deaths and hits, `g_footik` plants feet and aims guns, in equal bits
  (`game_bodies`, `game_feet`, `game_hands`). Tests: `bodies`, `feet`, `hands`.
  Corpses fade after `g_corpsefade` seconds, 600 by default.
- Saved state, built: `shim/ee/guest_state.h` copies the guest or what changed. `guest_state_test`,
  `guest_rollback_test`.
- Audio, built: exact frames per tick, one mix thread, 2 s music read ahead, 5 ms dry fade, 6 dB bus
  headroom and a -0.3 dBFS limiter. `audio_path_test`.
- Viewport, built: the frame fit, the menu, the HUD safe area and all text run on MoTech modules at any output size.
  Past 16:9 the guest's 2D draws keep their 16:9 shape. In gameplay with HUD layout Corners they
  anchor to the edges, and every other screen stays in the centred box. `gs_gpu_bridge_test`.
- Host mix, built: the SPU2 voices, the stream music and the MoTech mixer, the Audio plugin of the engine, are three
  buses. `s_volume`, `s_musicvolume` and `s_sfxvolume` apply from the next tick. `client_test`.
- Harness floors, built: `code/sys/sys_floors.h` holds per scenario startup and steady ceilings for worst frame, p99,
  hitches and underruns, enforced by `frame_timing_test`. Ceilings only move down.

## RNG and interpolation milestones

These stand under the Phase 4 tick clock and every replay. Widescreen and the Frame Limit belong here.

- Milestone A, one seedable random seam. Every draw and reseed of the game generator goes through
  `code/game/g_rng.h`. The cvar `g_rngSeed` pins
  the seed through MoTech, so a run replays the same draws. Done. The promoted dispatch
  (`newrndseed`, `newrnd`, `newrnd2`) calls the seam, proven by `game_native_util_test`. Interpreted guest draws
  stay outside it until promoted.
- Milestone B, one timing module. Every wait, frame cap and menu period goes through `code/sys/sys_time.h`.
  Done: the gameplay cap (`Pacer`), menu period (`menu_wait_ns`), guest idle wait (`sleep_for`), the cap
  period (`cap_period_ns`) and menu event wait (`menu_event_wait_ms`). `tests/time_test.cpp` uses a fake clock.
- Milestone C, interpolation with widescreen and the Frame Limit. The options Widescreen, Field of View and Frame Limit
  apply on desktop and native hosts. Built so far:
  - Hor plus: `dfs_matrixPerspective` widens the horizontal axis by the output aspect over 4 by 3 (16 by 9 up to 32 by
    9) and keeps the vertical field. The host passes it through `dfs_viewSet`. The next player matrix multiply widens
    `tanX` to match, so culling follows the picture. A set Field of View replaces `tanY` and `tanX`. `view_test`.
  - Tick grid: `sys_time` holds the exact tick starts and alpha. `code/sys/sys_interp.h` blends camera and transform
    poses with a teleport snap guard. `tests/interp_test.cpp` and `tests/frame_limit_test.cpp` prove the math and pacing.
  - Frame Limit: the host presents the held frame again up to the cap while the guest idles. It ends one cap period
    before the next tick, so the picture never exceeds the cap.
  - Open: guest records still draw the guest way until each record type feeds `submit_mesh` from interpolated poses.

- First light sits in Phase 1: the disc boots over PS2 shims, draws a picture and takes input.
- Stable first light follows Milestone C, proven by the frame time floors.
- Milestone D (near 75% decomp): a console mode and a deterministic level and mode loader tied into demo replay.

## Android

The APK carries arm64-v8a, armeabi-v7a, x86_64 and x86.
