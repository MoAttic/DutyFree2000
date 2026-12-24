# Hardware shim removal plan

Phases 3 and 4 move off PS2 hardware shims in vertical slices, each proven by telemetry before removing its guest path.

## Where the time goes today

- The EE program runs through the R5900 interpreter (`code/game/g_r5900_interp.cpp`), with promoted native functions
  taking over one at a time.
- The GS decodes on its own raster thread, fed by the bounded queue of `shim/gs/gs_queue.h`. A full queue, one
  field, blocks the guest. FINISH and SIGNAL reach it as INTC 0.
- Each primitive becomes a GPU draw in a command list. The present thread replays the lists on the GL device, or on
  the soft device when headless, and shows the field. Guest memory stays the texture and transfer memory.
- Audio is mixed per guest field and pulled through a jitter buffer.

## Telemetry

The `diag_telemetry_fields` option ends a run after N fields and prints one `telemetry:` line for the startup window
(the first 600 fields) and one for the steady state. Each line holds the worst, p99 and p50 CPU time, render time,
frame interval, GPU time (or unavailable without a timer), hitches above 1.5 field periods and catch up bursts. A
last line counts audio underruns. `frame_timing_test` runs it on the disc in `DF_DISC_PATH`, with
`DF_FRAMESTATS_FIELDS` for the length and `DF_TELEMETRY_OUT` for the lines.

## Phase 3: native renderer, world and UI

- Renderer registry in `code/renderer`, Quake 3 style: textures and materials registered once by content, draws
  submitted every frame, storage that grows with use and no fixed counts beyond the host GPU texture size class.
- GS seam: a native draw is placed in the guest packet stream by id, so it draws in order with guest draws into the
  same frame and depth buffers, and a replayed frame draws it again. Built: a GIF A+D write of the draw id to register
  0x7e (`R_NATIVE_DRAW`, by `gs_native_packet`) rasterizes the quads in `shim/gs/gs_native.cpp`. A released id
  draws nothing. `tests/gs_native_test.cpp` proves order, replay, texture, scissor, mask and no fixed count.
- Presentation: the displayed frame is a GPU target, GL 3.3 or ES 3.0 on desktop and EGL with ES 3 on Android,
  placed by `sys::fit_output`. Filter and brightness are GPU parameters. The menu and counter draw over it.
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
  - `tests/gs_texel_lift_test.cpp` proves parity, reuse, invalidation, growth.
- UI: menus, fonts and HUD submit native quads in top left design space. Built for Options Menu and FPS counter:
  - `MenuRenderer` draws via `ui::QuadSink`. `renderer::NativeQuadSink` (`code/renderer/r_ui.h`) registers font and
    prompt atlases once, clips quads to the panel, and submits ordered runs with `submit_quads`.
  - `renderer::build_overlay` returns `sys::OverlayFrame` (`code/sys/sys_overlay.h`). Every GPU device draws it and
    caches textures. Headless uses `SoftCanvas`. `tests/native_ui_test.cpp` proves parity and panel clipping.
- GPU proofs: parity is visual, 8 of 255 per channel and 0.5 percent of pixels past it. `gpu_parity_test` and
  `gpu_gl_parity_test` run analytic scenes on the soft and GL devices. `gpu_sizes_rates_test` feeds odd sizes and
  rates to a recording fake. `gpu_cost_test` holds GPU p99 under 4 ms on the disc.

## Phase 4: native simulation tick and audio

- Tick clock, built: `sys::TickClock` (`code/sys/sys_time.h`) keeps a rate of two integers, 60000 ticks per 1001 s
  NTSC and 50 per 1 s PAL. Tick n starts at floor(n * per / ticks), so 100000 ticks drift by nothing. `advance`
  returns a count, so the step never sees wall time. A stall past the catch up bound keeps the grid phase. `alpha`
  is an integer remainder. `sys::VblankClock` wraps it for the guest kernel.
- Audio mixes against the tick clock with a nominal resample ratio and a slow device trim. Built: `snd_clock.h`
  owes exact frames per tick (4004 per five NTSC ticks, 960 PAL). `AudioRing` resamples linearly, trimmed up to 0.5
  percent by smoothed fill, so no device underruns. The ring grows with no fixed cap. `audio_clock_test`.
- Viewport, built: the frame fit, the menu panel, the HUD safe area and all text run on the MoTech viewport, UI and
  font modules at any output size. The text is one distance field atlas that the overlay shader sharpens.
- Host mix, built: the SPU2 voices and the stream music are two buses of the MoTech mixer, the Audio plugin of the
  engine. It reads `s_volume`, `s_musicvolume` and `s_sfxvolume` at every mix. `client_test`.
- Harness floors, built: `code/sys/sys_floors.h` holds per scenario startup and steady ceilings for worst frame, p99,
  hitches and underruns, enforced by `frame_timing_test`. Ceilings only move down.

## RNG and interpolation milestones

These stand under the Phase 4 tick clock and every replay. Widescreen and frame rate unlock belong here.

- Milestone A, one seedable random seam. Every draw and reseed of the game generator goes through
  `code/game/g_rng.h`. The cvar `g_rngSeed` pins
  the seed through MoTech, so a run replays the same draws. Done. The promoted dispatch
  (`newrndseed`, `newrnd`, `newrnd2`) calls the seam, proven by `game_native_util_test`. Interpreted guest draws
  stay outside it until promoted.
- Milestone B, one timing module. Every wait, frame cap, unlock and menu period goes through `code/sys/sys_time.h`.
  Done: the gameplay cap (`Pacer`), menu period (`menu_wait_ns`), guest idle wait (`sleep_for`), cap and vsync
  unlock (`frame_policy`) and menu event wait (`menu_event_wait_ms`). `tests/time_test.cpp` uses a fake clock.
- Milestone C, interpolation with widescreen and unlock. The options Widescreen, Field of View and Frame Rate Unlock
  apply on desktop and native hosts. Built so far:
  - Hor plus: `dfs_matrixPerspective` widens the horizontal axis by the output aspect over 4 by 3 (16 by 9 up to 32 by
    9) and keeps the vertical field. The host passes it through `dfs_viewSet`. The next player matrix multiply widens
    `tanX` to match, so culling follows the picture. A set Field of View replaces `tanY` and `tanX`. `view_test`.
  - Tick grid: `sys_time` holds the exact tick starts and alpha. `code/sys/sys_interp.h` blends camera and transform
    poses with a teleport snap guard. `tests/interp_test.cpp` and `tests/unlock_test.cpp` prove the math and pacing.
  - Unlock: the cap is gone and the host presents the held frame again above 60 Hz while the guest idles, ending
    before the next tick, so the step never moves.
  - Open: guest records still draw the guest way until each record type feeds `submit_mesh` from interpolated poses.

- First light sits in Phase 1: the disc boots over PS2 shims, draws the first picture, and takes input.
- Stable first light (current priority) follows Milestone C and stable FPS, proven by checked in frame time floors.
- Milestone D (near 75% decomp): a Source style console mode and a deterministic level and mode loader tied into
  demo replay, built for later plugins.

## Android

The APK carries arm64-v8a and x86_64, so x86_64 hosts such as Waydroid run native code instead of translated ARM.
