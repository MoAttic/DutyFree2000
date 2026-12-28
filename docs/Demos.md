# Demos

You can record one player on one level and play it back as a demo. `tests/demo_test.cpp` covers this.

## Data folder

The game keeps settings, saves, mods and demos in `user/`, inside its data folder.

| Install | Data folder |
| --- | --- |
| Portable | The folder that holds `portable.txt` |
| Windows | `%LOCALAPPDATA%\DutyFree2000` |
| Linux | `~/.local/share/TimeSplitters/Recomp` |
| Android | The app's private storage |

See `code/sys/sys_video.cpp`, `code/sys/sys_file.cpp` and `packaging/android/activity.cpp`.

## Record

1. Add `seta g_demoRecord 8` to `user/config.cfg`.
2. Start the game and play a single player level.
3. Quit, or leave the level. The game writes `user/demos/demo08.raw`.
4. Remove the line. The game refuses to start while that file exists and the line is set.

The Europe edition names the file `paldemo08.raw`. Numbers run from 1 to 99, and 1 to 7 replace disc demos.
Recording needs `g_rngSeed`, `sim_tier` and `net_mode` at 0. See `shim/boot/game_demo.cpp`.

The recording holds the buttons, the sticks and the turns of the mouse.

## Play

Add `seta g_demoPlay 8` to `user/config.cfg` to play demo 8 at start.
Demo files in `user/demos/` also join the title screen demo cycle.

A mod ships its demos in `game/demos/`. A mod file wins over a user file. See `code/qcommon/com_demo.h`.
