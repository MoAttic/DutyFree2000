# Hardware shim removal plan

Phases 3 and 4 move the game off the PS2 hardware shims in small vertical slices. Each slice keeps the guest path
working beside it and is proven by the frame telemetry harness before the guest path for that slice is removed.

## Where the time goes today

- The EE program runs through the R5900 interpreter (`code/game/g_r5900_interp.cpp`), with promoted native functions
  taking over one at a time.
- The GS is a software rasterizer (`shim/gs/gs_draw.cpp`) that runs inline on the guest thread.
- Each displayed field is read back from GS memory, deinterlaced and handed to the host as a CPU image.
- Audio is mixed per guest field and pulled through a jitter buffer.

## Telemetry

`TS_FRAMESTATS=N` ends a run after N fields and prints one `telemetry:` line for the startup window (the first 600
fields) and one for the steady state. Each line holds the worst, p99 and p50 CPU time, render time, frame interval,
hitches above 1.5 field periods and catch up bursts. A last line counts audio underruns. `frame_timing_test` runs
it on the disc in `DF_DISC_PATH`, with `DF_FRAMESTATS_FIELDS` for the length and `DF_TELEMETRY_OUT` for the lines.

## Phase 3: native renderer, world and UI

- Renderer registry in `code/renderer`, Quake 3 style: textures and materials registered once by content, draws
  submitted every frame, storage that grows with use and no fixed counts beyond the host GPU texture size class.
- GS seam: a native draw is placed in the guest packet stream by id, so it draws in order with guest draws into the
  same frame and depth buffers, and a replayed frame draws it again. Built: a GIF A+D write of the draw id to register
  0x7e (`R_NATIVE_DRAW`, by `gs_native_packet`) rasterizes the quads in `shim/gs/gs_native.cpp`. A released id
  draws nothing. `tests/gs_native_test.cpp` proves order, replay, texture, scissor, mask and no fixed count.
- Presentation: the displayed frame is a GPU texture, SDL on desktop and EGL with GLES 2 (`code/sys/sys_gles.cpp`) on
  Android, placed by `sys::fit_output`. Filter and brightness are GPU parameters. The menu and counter draw over it.
- World: level geometry, sky, effects and texels are read from guest records once into native records, then drawn
  as native meshes. Each record type moves alone and is checked against the guest picture. Built, the mesh seam:
  - `register_mesh` takes `Vertex` (x, y, z, u, v, r, g, b, a) and an optional index list. Equal content gives one
    `MeshHandle` by hash and byte compare. No fixed count.
  - `submit_mesh` takes a `MeshDraw` (model and view projection, cull mode) and shares the id counter of
    `submit_quads`, so `release_draws_before` frees both. Matrices are row major for row vectors, as
    `sys::view_from_pose` writes them, with clip depth 0 at near to w at far.
  - The `R_NATIVE_DRAW` write clips at the near plane, culls, interpolates UV and color perspective correct, and
    tests and writes the GS Z buffer (larger is nearer, as the guest). Scissor, texture and Opaque, Alpha, Add apply.
  - `tests/world_mesh_test.cpp` proves it, with poses from `sys_interp.h`.
- World texels, built: a guest texture level and its CLUT decode once, through the guest decoder, into a linear
  0xAABBGGRR record registered by `register_texture`, so equal content shares one `TextureHandle`.
  - The cache in `shim/gs/gs_draw.cpp` keys on format, base, size, alpha rules and a CLUT hash, with no fixed count.
  - Each 8 KB GS page has a write stamp. `gs_px_write` sets it, so BITBLTBUF and HWREG moves do. Each draw stamps its
    frame and depth pages first, so a write or render to texture lifts again. A draw never samples its own target.
  - Lifted sampling skips the swizzled fast paths. `gs_lift_enabled` false restores the guest path.
  - `tests/gs_texel_lift_test.cpp` proves parity, reuse, invalidation, growth.
- UI: menus, fonts and the HUD submit native quads in a design space with the origin at the top left. Built for the
  Options Menu and the FPS counter:
  - `MenuRenderer` draws through `ui::QuadSink`. `renderer::NativeQuadSink` (`code/renderer/r_ui.h`) registers the
    font and prompt atlases once, cuts quads to the panel, and submits each ordered run with `submit_quads`.
  - `renderer::build_overlay` returns a `sys::OverlayFrame` (`code/sys/sys_overlay.h`) and frees old draws.
    `sys::OverlayPainter` feeds an `OverlayDevice` that uploads each texture once.
  - Desktop draws it with SDL3 `RenderGeometry` (`sys::draw_overlay`) and Android through `native_frame` into
    `sys_gles.cpp`, both with cached textures. Without a GPU device `SoftCanvas` rasterizes the same quads.
  - `tests/native_ui_test.cpp` proves emission, one font texture, layout parity, the panel cut and submission.

## Phase 4: native simulation tick and audio

- Tick clock, built: `sys::TickClock` (`code/sys/sys_time.h`) keeps a rate of two integers, 60000 ticks per 1001 s
  NTSC and 50 per 1 s PAL. Tick n starts at floor(n * per / ticks), so 100000 ticks drift by nothing. `advance`
  returns a count, so the step never sees wall time. A stall past the catch up bound keeps the grid phase. `alpha`
  is an integer remainder. `sys::VblankClock` wraps it for the guest kernel.
- Audio mixes against the tick clock with a nominal resample ratio and a slow device trim. Built: `snd_clock.h`
  owes exact frames per tick (4004 per five NTSC ticks, 960 PAL). `AudioRing` reads through a linear resampler
  trimmed up to 0.5 percent by smoothed fill, so a fast or slow device never underruns. The ring grows with no fixed
  cap and primes at startup, pause and a dry ring. `audio_clock_test`.
- Harness floors, built: `code/sys/sys_floors.h` holds per scenario startup and steady ceilings for worst frame, p99,
  hitches and underruns, enforced by `frame_timing_test`. Ceilings only move down.

## RNG and interpolation milestones

These stand under the Phase 4 tick clock and every replay. Widescreen and frame rate unlock belong here.

- Milestone A, one seedable random seam. Every draw and reseed of the game generator goes through
  `code/game/g_rng.h`. `TS_RNG_SEED` or `game_rng_pin` pins the seed, so a test replays the same draws. Done. The
  promoted dispatch (`newrndseed`, `newrnd`, `newrnd2`) calls the seam, proven by `tests/game_native_util_test.cpp`.
  Interpreted guest draws stay outside it until promoted.
- Milestone B, one timing module. Every wait, frame cap, unlock and menu period goes through `code/sys/sys_time.h`.
  Done: the gameplay cap (`Pacer`), menu period (`menu_wait_ns`), guest idle wait (`sleep_for`), cap and vsync
  unlock (`frame_policy`) and menu event wait (`menu_event_wait_ms`). `tests/time_test.cpp` uses a fake clock.
- Milestone C, interpolation with widescreen and unlock. The options Widescreen, Field of View and Frame Rate Unlock
  apply on desktop and native hosts. Built so far:
  - Hor plus: `dfs_matrixPerspective` widens the horizontal axis by the output aspect over 4 by 3 (16 by 9 up to 32 by
    9) and keeps the vertical field. The host passes it through `dfs_viewSet`. The next player matrix multiply widens
    `tanX` by the same scale, so culling matches the picture. A set Field of View replaces `tanY` and `tanX`.
    `tests/view_test.cpp` proves it.
  - Tick grid: `sys_time` holds the exact tick starts and alpha. `code/sys/sys_interp.h` blends camera and transform
    poses with a teleport snap guard. `tests/interp_test.cpp` and `tests/unlock_test.cpp` prove the math and pacing.
  - Unlock: the gameplay cap is gone and the host presents the held frame again above 60 Hz while the guest idles,
    ending before the next tick, so the step never moves.
  - Open: guest records still draw the guest way, so extra presents repeat the picture until each record type feeds
    `submit_mesh` from interpolated poses.

- Milestone D (near 75% decomp), in game console and deterministic dynamic loader. Add a Source style console mode
  paired with a deterministic dynamic level and mode loader tied into standard demo replay, built for later plugins.

## Android

The APK carries arm64-v8a and x86_64, so x86_64 hosts such as Waydroid run native code instead of translated ARM.
