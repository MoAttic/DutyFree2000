# Hardware shim removal plan

The port moves off PS2 hardware shims in vertical slices, each proven by telemetry before its guest path goes. Phase
numbers and gates are those of [CakeUnbake](https://github.com/MoAttic/CakeUnbake/blob/main/docs/Phases.md).

## Where the time goes today

- The EE program runs through the R5900 interpreter (`code/game/g_r5900_interp.cpp`), with promoted native functions
  taking over one at a time.
- The GS decodes on its own raster thread, fed by the bounded queue of `shim/gs/gs_queue.h`. A full queue, one
  field, blocks the guest. `FINISH` and `SIGNAL` reach it as `INTC` 0.
- Each primitive becomes a GPU draw in a list. The present thread replays the lists on the MoTech GL device and shows
  the field. Guest memory stays the texture and transfer memory.
- Audio is mixed per guest field and pulled through a jitter buffer.

## Telemetry

`diag_telemetry_fields` ends a run after N fields. It prints one `telemetry:` line for the first 600 fields and one for
the steady state: the worst, p99 and p50 of CPU, render, frame interval and GPU time, hitches above 1.5 field periods
and catch up bursts. A last line counts audio underruns. `frame_timing_test` proves the report on fake clocks.

The `benchmark:` line of the same run counts the frames that were shown: minimum, average and 1 percent low FPS, the
p50, p95 and p99 frame time, processor time for each frame over all threads, GPU time and peak memory. A number the host
does not have reads `unavailable`. `benchmark_test`.

## The Tiny target

Tiny is the build for a small 64-bit ARM board with 256 MiB for the game. It uses no GPU: `DF_VIDEO=software` draws every
list on the software device of MoTech and puts the picture into the window from memory. SDL is built without OpenGL, and
the automatic Render Scale is the frame at its own size.

- `ci/tiny.sh` cross builds it with the preset `linux-arm64-tiny-release` and starts it under an emulator.
- `df_tiny_bench` draws a fixed scene in the shape of a match, without a disc. Two runs draw the same pictures,
  on any number of `--threads`. The game and the benchmark use every processor for the rows of a picture.
- The target is 1080p at 60 FPS. No board has run it yet.

## Stable first light: before Phase 3

First light follows Port Gate 1: the disc boots over PS2 shims, draws a picture and takes input. Milestones A to E then
close in order. Stable first light needs all five and the frame time floors.

- Milestone A, one seedable random seam. Done. Every draw and reseed goes through `code/game/g_rng.h`, and `g_rngSeed`
  pins the seed through MoTech. The promoted `newrndseed`, `newrnd` and `newrnd2` call it: `game_native_util_test`.
  Interpreted guest draws stay outside it until promoted.
- Milestone B, one timing module. Done. Every wait, frame cap and menu period goes through `code/sys/sys_time.h`.
  `sys::SimClock` is the MoTech step clock at an exact rate, 60000 ticks per 1001 s in the USA and 50 per 1 s in PAL.
  `time_test`, `frame_timing_test`.
- Milestone C, display timing off. Done. The host display drives nothing. `sys::SimClock` decides when a tick runs, and
  `start_tick` in `shim/ee/kernel.cpp` starts the picture, the pads and the sound. The guest vblank is an event that the
  tick raises after them. The kernel holds the rate, and input and simulation read it there. `frame_timing_test`.
- Milestone D, native mouse look. Done. `binding::MouseLook` (`code/client/in_look.h`) turns a `motech_look` at every
  input poll, and the hook on `playerTick` adds the turn to the two view angles of the guest. A spawn, a teleport or a
  camera cut resets it. The turn travels in the MoTech command and in a recorded demo. `look_test`.
  The gyro of a gamepad joins the same turn: `binding::GyroAim` (`code/client/in_gyro.h`) runs each reading through
  `motech_gyro`, beside the mouse and the sticks of the guest. The sensors run only in play and with Gyro aim on.
  `client_test`, `window_input_test`. No test uses a real gamepad.
- Milestone E, interpolation with Widescreen, Field of View and Frame Limit on desktop and native hosts. Built so far:
  - Hor plus: `dfs_matrixPerspective` widens the horizontal axis by the output aspect over 4 by 3 and keeps the
    vertical field. `dfs_viewSet` passes it and `tanX` follows, so culling matches the picture. `view_test`.
  - Tick grid: `code/sys/sys_interp.h` blends the camera through `motech_interp` with a teleport snap guard. `interp_test`.
  - Frame Limit: the host presents the held frame again up to the cap while the guest idles. It ends one cap period
    before the next tick. The alpha of each
    extra present comes from the MoTech picture clock, locked to the cap when a tick holds a whole number of its
    periods, so a late wake up moves nothing there. `frame_limit_test`.
  - Present pacing: `sys::PresentPacer` measures the work of each show. With VSync the presenter takes a picture as
    late as the next refresh allows, and the guest makes an extra picture only when the presenter gives it a turn. So
    no picture ages behind a swap and no redraw is queued that nobody sees. The `latency:` line of a telemetry run
    splits the way of a picture into its stages. `present_latency_test`.
  - Frame redraw: `gs_gpu_redraw` draws the kept frame again at each extra present, in targets of the bridge. A mesh
    that knows its camera tick (`MeshDraw::tick_view`) is clipped again for `renderer::interpolated_view`, on the way
    from the view of its tick to the next. All else is drawn as it was. `world_mesh_test`, `interp_test`.
  - World marks: a packet in the draw list says that the guest draws after it are the world of a camera tick
    (`bgGfx`) or stand still (the weapon, and all from `ipGfx` on). The redraw takes each world triangle over to the
    later view by its depth, in every Lighting mode. Networked matches have no marks. `room_view_test`.
  - Open: a prop or a character moves by itself once a tick, until its pose is blended too. Split screen stands at the
    tick, since the live camera follows one player.
  - Late look: every picture of a running level reads the devices (`ui::listen`) and turns its view by what the mouse
    did and that view does not hold yet (`dfs::look::late`). Each camera tick keeps the turn it took, so a known next
    view counts only its missing part. The engine takes the same events with the next pump, so the next tick turns them
    once and no press is lost. Past `kLateLimitDegrees` the picture waits for the tick, since the guest draws only what
    its own view sees. Scenes, demos and split screen turn nothing late. `late_look_test`.
  - Open: guest records still draw the guest way until each record type feeds `submit_mesh` from interpolated poses.
- Viewport, built: the frame fit, the menu, the HUD safe area and all text run on MoTech modules at any output size.
  Past 4:3 the guest's 2D draws keep their shape in a centred box, or at the edges with HUD layout Corners.
  `gs_gpu_bridge_test`.
- Split screen layout, built: the native `playerSetWindow` cuts the screen with the MoTech viewport grid for any number
  of local players, and `dlFillRectangle` skips the black frame where two views meet, so no dark line is left.
  `game_native_common_test`, `gpu_sizes_rates_test`.
  - Open: the guest reads four pads and keeps four players in its prop view bits, its awards and its demos.
- Display filters, built: `sys_display_filters` sends each show through the CRT filter and then the OLED care filter
  of MoTech. Each has its own row on the HUD page, and both start Off. `display_filters_test`.
- Floors, built: `code/sys/sys_floors.h` holds startup and steady ceilings for worst frame, p99, hitches and
  underruns per scenario, enforced by `frame_timing_test`. Ceilings only move down.

Near 75% decomp, a console mode and a deterministic level and mode loader tie into demo replay.

## Phase 3: native renderer, world and UI

- Renderer registry in `code/renderer`: textures and materials are registered once by content. Draws are submitted
  every frame. A store MUST grow with use and MUST NOT have a fixed count.
- GS seam, built: a write of the draw id to register 0x7e (`R_NATIVE_DRAW`, by `gs_native_packet`) rasterizes the quads
  in `shim/gs/gs_native.cpp`, in order with guest draws. A replayed frame draws it again and a released id draws
  nothing. `gs_native_test`.
- Presentation: `sys::fit_output` places the displayed frame. By itself the Render Scale follows its height. Desktop uses GL 3.3 or ES 3.0 and Android EGL with ES 3.
  Filter and brightness are GPU parameters. The menu draws over it.
- World: guest records are read once into native records, then drawn as native meshes. Each record type moves alone
  and is checked against the guest picture. Built, the mesh seam:
  - `register_mesh` takes `Vertex` (x, y, z, u, v, r, g, b, a) and an optional index list. Equal content gives one
    `MeshHandle` by hash and byte compare.
  - `submit_mesh` takes a `MeshDraw` and shares the id counter of `submit_quads`, so `release_draws_before` frees both.
    Matrices are row major for row vectors, with clip depth 0 at near to w at far.
  - The draw clips at the near plane, culls and interpolates perspective correct. It tests and writes the GS Z buffer,
    where larger is nearer. Scissor, texture and Opaque, Alpha, Add apply. `world_mesh_test`.
- World texels, built: a guest texture level and its `CLUT` decode once into a linear 0xAABBGGRR record. The cache in
  `shim/gs/gs_draw.cpp` keys on format, base, size, alpha rules and a `CLUT` hash, with no fixed count.
  - Each 8 KB GS page has a write stamp that `gs_px_write` and each draw set, so a write or render to texture lifts again. A draw never samples its own
    target. `gs_texel_lift_test`.
- UI: menus, fonts and HUD submit native quads in top left design space. Built for Options Menu and FPS counter:
  - `MenuRenderer` draws through `renderer::NativeQuadSink` (`code/renderer/r_ui.h`), which clips quads to the panel.
  - `renderer::build_overlay` returns `sys::OverlayFrame` (`code/sys/sys_overlay.h`). `native_ui_test`.
- GPU proofs: `gs_picture_test`, `gpu_gl_test`, `gpu_sizes_rates_test` and `gpu_cost_test`.

## Phase 4: guest OS and audio microcode

- Simulation step, built: one engine tick is one guest field, fed by one MoTech command per player
  (`shim/boot/game_sim.h`). `sim_tier` picks a tier, `net_mode` a match in it and `g_ragdoll` the bodies.
  `g_ragdoll` is 1, the rest 0.
- Bodies, built: `g_ragdoll` blends deaths and hits, `g_footik` plants feet and aims guns. Tests: `bodies`, `anatomy`,
  `feet`, `hands`. `game_anatomy.h` reads which joint each bone is, so no knee or elbow bends the wrong way. Corpses fade after `g_corpsefade` seconds, 600 by default.
- Saved state, built: `shim/ee/guest_state.h` copies the guest or what changed. `guest_state_test`,
  `guest_rollback_test`.
- Audio, built: exact frames per tick, one mix thread, 5 ms dry fade, 6 dB bus headroom and a -0.3 dBFS
  limiter. The MoTech limiter follows the headphone crossfeed. A lost output comes back by itself, and an error on
  the thread leaves silence. `audio_path_test`, `audio_output_test`.
- Voices, built: the four phases of the PS2 envelope in integer steps, on the tick clock and on the mix thread alike.
  `audio_clock_test`.
- Music, built: one MoTech transport track, decoded whole, faded over 5 ms and looped at one exact frame. The
  setup turns each track of the disc into an Ogg Vorbis file, which the game plays. `music_test`.
- Host mix, built: the SPU2 voices, the stream music and the MoTech mixer, the Audio plugin of the engine, are three
  buses. A stopped engine sound fades over 5 ms and a full mixer gives up its quietest one. `audio_path_test`.
  `s_volume`, `s_musicvolume` and `s_sfxvolume` apply from the next tick. `client_test`.

## Android

The APK carries arm64-v8a, armeabi-v7a, x86_64 and x86.
