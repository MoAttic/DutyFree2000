# Hardware shim removal plan

Phases 3 and 4 move the game off the PS2 hardware shims in small vertical slices. Each slice keeps the guest path
working beside it and is proven by the frame telemetry harness before the guest path for that slice is removed.

## Where the time goes today

- The EE program runs through the R5900 interpreter (`code/game/g_r5900_interp.cpp`), with promoted native functions
  taking over one function at a time.
- The GS is a software rasterizer (`shim/gs/gs_draw.cpp`) that runs inline on the guest thread as packets arrive.
- Each displayed field is read back from GS memory, deinterlaced and handed to the host as a CPU image.
- Audio is mixed per guest field and pulled by the device through a jitter buffer (`code/client/snd_ring.h`).

## Telemetry

`TS_FRAMESTATS=N` ends a run after N fields and prints one `telemetry:` line for the startup window (the first 600
fields) and one for the steady state. Each line holds the worst, p99 and p50 CPU time (guest program plus audio mix),
render time (GS rasterizing plus display readout and present), frame interval, hitches above 1.5 field periods and
catch up bursts. A last line counts audio underruns. `frame_timing_test` runs it on a disc given by `DF_DISC_PATH`,
with `DF_FRAMESTATS_FIELDS` for the length and `DF_TELEMETRY_OUT` to keep the lines.

## Phase 3: native renderer, world and UI

- Renderer registry in `code/renderer`, Quake 3 style: textures and materials registered once by content, draws
  submitted every frame, storage that grows with use and no fixed counts. The only fixed size is the GPU texture size
  class of the host.
- GS seam: a native draw is placed in the guest packet stream by id, so it draws in order with guest draws into the
  same frame and depth buffers. A replayed frame draws it again. Built: a GIF A+D write of the draw id to register
  0x7e (`R_NATIVE_DRAW`, built by `gs_native_packet`) rasterizes the quads in `shim/gs/gs_native.cpp`. A released id
  draws nothing. `tests/gs_native_test.cpp` proves order, replay, texture, scissor, mask and no fixed count.
- Presentation: the displayed frame becomes a texture on a hardware path (SDL GPU on desktop, GLES on Android)
  instead of a CPU copy into a locked window buffer. Scaling, brightness, the options menu and the HUD draw there.
  Built: desktop presents through an SDL texture and Android through `code/sys/sys_gles.cpp` (EGL and GLES 2), both
  placed by `sys::fit_output`. Filter and brightness are GPU parameters (`sys::Presentation`). The menu and the
  frame counter no longer compose pixels on the CPU: they draw as native quads over that frame (see UI below).
- World: level geometry, sky, effects and texels are read from guest records once into native records, then drawn
  as native meshes. Each record type moves alone and is checked against the guest picture.
- UI: menus, fonts and the HUD submit native quads in a design space with the origin at the top left. Built for the
  Options Menu and the FPS counter:
  - `MenuRenderer` draws through `ui::QuadSink`. `renderer::NativeQuadSink` (`code/renderer/r_ui.h`) registers the
    canonical font atlas and the prompt atlas once with `register_texture` and `register_material`, cuts quads to the
    panel, and submits each ordered run with `submit_quads`. No count is fixed.
  - `renderer::build_overlay` returns a `sys::OverlayFrame` (`code/sys/sys_overlay.h`) and frees old draws.
    `sys::OverlayPainter` places it and feeds an `OverlayDevice` that uploads each texture once.
  - Desktop draws it with SDL3 `RenderGeometry` and cached textures (`sys::draw_overlay`). Android hands it through
    `native_frame` to `sys_gles.cpp`, one GLES 2 textured program with cached GL textures. Frame pixels go up
    untouched, so the CPU scratch copy and blend are gone.
  - Without a GPU device `sys::draw_overlay` returns false and touches nothing. `SoftCanvas` rasterizes the same
    quads for headless use (`renderer::composite_soft`).
  - `tests/native_ui_test.cpp` proves emission, one font texture, layout parity, the panel cut and GPU submission.

## Phase 4: native simulation tick and audio

- Tick clock: one rational clock (60000/1001 for NTSC, 50 for PAL) as pure integer arithmetic shared by the frame
  loop and the native simulation. A stall drops wall time, never a tick, and the step never sees wall time.
- Presentation interpolates between the previous and current tick, so the display rate is free of the tick rate.
- Audio mixes against the tick clock with a nominal resample ratio and a slow device trim. Built: `snd_clock.h`
  owes exact frames per tick (4004 per five NTSC ticks, 960 PAL, zero drift). `AudioRing` reads through a linear
  resampler trimmed up to 0.5 percent by smoothed fill against target, so a fast or slow device never underruns or
  drops, and the ring grows with no fixed cap. Priming stays for startup, pause and a dry ring. `audio_clock_test`.
- Harness floors: a checked in table of the worst frame and p99 ceilings per scenario. Ceilings only move down.

## RNG and interpolation milestones

All three land before the Phase 4 tick clock, because the clock and every replay stand on them. Widescreen and the
frame rate unlock are part of this milestone, not a later add on.

- Milestone A, one seedable random seam. Every draw and every reseed of the game generator goes through
  `code/game/g_rng.h`. `TS_RNG_SEED` or `game_rng_pin` pins the seed, so a test replays a problem spot with the same
  draws. Done. The promoted dispatch (`newrndseed`, `newrnd`, `newrnd2`) calls the seam, and
  `tests/game_native_util_test.cpp` replays seeded draws through that dispatch. A draw made by interpreted guest code
  stays outside the seam until its function is promoted.
- Milestone B, one timing module. Every wait, frame cap, unlock and menu period goes through `code/sys/sys_time.h`.
  Done: the gameplay cap (`Pacer`), the menu period (`menu_wait_ns`), the guest idle wait (`sleep_for`), the cap
  and vsync unlock (`frame_policy`) and the desktop menu event wait (`menu_event_wait_ms`, one field, then the menu
  redraws). `tests/time_test.cpp` drives them on a fake clock.

- Milestone C, interpolation with widescreen and unlock. The options Widescreen, Field of View and Frame Rate Unlock
  apply on desktop and native hosts. Built so far:
  - Hor plus: `dfs_matrixPerspective` widens the horizontal axis by the output aspect over 4 by 3 (16 by 9 up to 32 by
    9) and keeps the vertical field. The host passes it through `dfs_viewSet`. After the guest sets `tanX` in
    `camTick`, the next matrix multiply of the player widens it by the same scale, so the frustum and portal
    culling match the picture in all three versions. A set Field of View replaces the one the game asks for in the
    projection, `tanY` and `tanX`. `tests/view_test.cpp` proves it.
  - Tick grid: `sys_time` holds exact 60000/1001 Hz and 50 Hz tick starts and the tick alpha in zero to one.
    `code/sys/sys_interp.h` blends camera and transform poses with a teleport snap guard.
    `tests/interp_test.cpp` and `tests/unlock_test.cpp` prove the math and the pacing.
  - Unlock: the gameplay cap is gone and the host presents the held frame again above 60 Hz while the guest idles,
    ending before the next tick, so the step never moves.
  - Still open: a frame drawn from interpolated state needs the native world renderer from Phase 3. Until then
    the extra presents show the same picture.

- Milestone D (near 75% decomp), in game console and deterministic dynamic loader. Add a Source style in game
  console mode paired with a deterministic dynamic level and mode loader tied into standardized demo replay code,
  designed cleanly for eventual in game console plugin support.

Every wait (idle in `shim/ee/kernel.cpp`, menu and cap in `code/renderer/r_main.cpp`, vsync in
`code/sys/sys_video.cpp`) reads its numbers from `sys_time`.

## Android

The APK carries arm64-v8a and x86_64, so x86_64 hosts such as Waydroid run native code instead of translated ARM.
