# End to end use cases

Play use cases that span several parts of the program. They are checked by hand or on a machine with a window, not by unit tests.

## Booting a program

- A program that runs to its end exits 0. One that reports a fault exits 3. A missing, empty or cut off program exits 1, and no program exits 2.
- The boot seeds the random generator from `rng_seed` and pins the generator of the guest.
- A `config.cfg` with a bad value, or one that is no console script, stops the boot with `Invalid config.cfg`.

## Sound

- A program that plays a tone is heard through the MoTech mixer at the volume the settings file holds.

## Picture and input

- A run without a window and a run in a window save the same picture.
- With the automatic Render Scale, a window twice the size of the frame saves a picture of that size.
- With `diag_capture_every` set, a run saves the first field it shows in each interval, even on a slow host.
- A capture run exits 0 as soon as it wrote frame number `diag_capture_max`, without a timeout or a signal.
- In a window, a key press reaches the pad of the guest.

## Ragdolls

- With as many ragdolls as the world holds lying in one heap, the game goes on stepping. The heap costs too much for a unit test.
- Shot from every side, exploded and dropped down stairs, no male or female character bends a knee, an elbow, a hip, a shoulder, the back or the neck the wrong way. The unit tests prove it on a made up skeleton, and only the disc holds the real two.
- A killed character plays its death animation from your disc up to the `release_s` of that clip in `data/death_clips.tsv`, in the air too, and then falls as a ragdoll. One that an explosion reaches is thrown after 0.4 s. This needs the animations of the disc, so no test runs it.

## Native functions against the disc

- With `diag_native_promote 0` an installed edition boots to the title screen. This needs your own disc, so no test runs it.
- A promoted native function leaves the same registers, memory and scratchpad as the recompiled guest code it replaces. This needs the program from your own disc, so no test runs it.

## Lighting option

This needs your own disc and a window, so no test runs it.

- In a level with its light scene, textures and bake, Baked draws the rooms with their textures times the lightmap, and Dynamic lights them at their corners. Both show the shadows of the sun.
- Both modes are as dark as Authentic where its artists painted shade or night: the shade of the pillars of 1935 Tomb, and the walls of the Chinese map.
- The weapon in the hand, the characters and the casings are as bright in Baked and Dynamic as in Authentic, beside a lamp too, and lamps keep their glow.
- Room edges meet the props, decals and glass of the guest with no gap, mirror image or flicker, at every Render Scale and in split screen.
- In a level that lacks a file, and in the main menu, the choice keeps Authentic and says why on the help line.
- A level without the files that is entered with Baked or Dynamic on draws its own rooms and says why once in the console.
- Turning Shadows on is refused, since no character shadow is drawn yet.
- The host's rooms have no fog in Authentic, Baked and Dynamic, as in the game. None of the 128970 room strips in the 27 level files of each edition has the fog bit of its GIF tag (PRIM.FGE) set, and no write of FOGCOL was found on the disc. That was read from the files. Watch in a live match that no code of the game sets PRIM.FGE for a room or writes FOGCOL.
- In a level with its light scene and textures, the host draws the rooms of Authentic too. They look as the game draws them, also where the light of a room pulses, flickers or goes out.

## Models, levels and animations as glb files

These need your own disc, so no test runs them. The unit tests use made up files.

- `df_tool open-check <disc> <empty folder>` refuses no file under `ob/`, `front/`, `anim/` or `bg/`, and names none of them as different.
- The same check names no difference in the six packs, which the game gets from the open files, and no file of them without an open form.
- The main menu shows its models and plays its animations, and a match starts from it. An edited `models/front` or `models/anim` file shows in the game.
- A pad of `defs/pads/data/level1.json` with another position is where the computer players walk. An edited picture of `textures/misc` shows in the menus.
- `models/chrs/chr01.glb` opens in an editor and stands upright. Its materials carry the numbers of its textures.
- `levels/level1/level1.glb` opens with one node for each room, which holds its parts, floors, walls and glass panes.
- An editor must write the custom properties and the attributes back. In Blender both are options of the glTF export. Without the custom properties the game refuses the file. Without the attributes every part gets new strips, and a moved floor is refused.
- A model with a moved corner shows it in the game. A model with more triangles than fit into the space of the old ones is refused with the bytes it needs.

## Music as Ogg files

These need your own disc, so no test runs them. The unit tests use made up tracks.

- `df_tool open-check <disc> <empty folder>` compares 27 music tracks with their open files and names none of them as different. It also prints the region that the game reads from `pack.json`.
- A level plays its music without a seam where the track starts again.
- An edited `audio/music/1027.ogg` plays in the main menu, and so does `audio/music/1027.ogg` of the selected mod. Any rate will do, with two channels.
- The first start after an update turns the music of an older install into Ogg files without the disc. Files that the player edited stay.

## Playing without the disc

These need your own disc, so no test runs them. The unit tests use a made up disc and guest.

- Setting up from a disc writes no `disc.bin`, and the disc image stays as it was. The game then starts with the image moved away.
- The front end, a story level and an arcade match load. The log names no sector that the edition lacks.
- An edited open file of each pack shows in the game, such as a texture, a model, a level and a sound.
- An install of an older release still starts, and its `disc.bin` stays where it is.
- The music of a level starts within a second of the level, on a phone too.

## Light scenes of the levels

These need your own disc, so no test runs them. The unit tests use made up level files.

- Setting up from a disc writes `levels/levelN.light_scene.bin` and `.json` for each story and arcade level, and prints no `no lighting data for` line.
- Each of those levels also gets `levels/levelN.painted_light.bin`, and its rooms draw lit in Baked and Dynamic, outdoor rooms with no lamp nearby too.
- The last light of an outdoor level is its sun. On 1935 Tomb the ground is as bright as in Authentic, the pillars cast shadows the way Authentic's do, and rooms below ground get no sun.
- Setting up twice from one disc writes the same bytes, on every machine.
- `levels/lighting_version.txt` names the version of this data. The first start after an update that changes it removes every `levels/levelN.*.*` file, bakes included, and writes new ones from the open levels and the textures of the install. Baked then needs a new bake of each level.
- Each surface of a room faces into the room.
- Torches and flares are not in a light scene. The game queues them anew every frame, so no level file holds them.
- Lights of props that the level setup places are not in a light scene, and Map Maker levels get none.

## Profiling

A profile build times every function and zone as one call tree. A release holds none of it.

- `cmake --preset profile && cmake --build --preset profile` builds it with the MoTech profiler.
- `MOTECH_PROFILE_DIR=<folder> <program>` writes `calls.txt`, `spans.jsonl`, `metrics.txt` and `trace.json` into `<folder>/run-<process>-1`.
- On Android `adb shell setprop debug.motech.profile <folder of the app>` starts a run and `off` ends it. End the run before the app leaves the screen, or the totals are lost.
- `ci/ci.sh budget` fails when a frame sends more to the driver than its budget.
