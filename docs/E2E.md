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
- In a window, a key press reaches the pad of the guest.

## Ragdolls

- With as many ragdolls as the world holds lying in one heap, the game goes on stepping. The heap costs too much for a unit test.
- A killed character plays its death animation from your disc for 0.4 s, in the air too, and then falls as a ragdoll. This needs the animations of the disc, so no test runs it.

## Native functions against the disc

- A promoted native function leaves the same registers, memory and scratchpad as the recompiled guest code it replaces. This needs the program from your own disc, so no test runs it.

## Lighting option

This needs your own disc and a window, so no test runs it.

- Choosing Baked or Dynamic keeps Authentic, leaves the picture unchanged and says why on the help line.
- Turning Shadows on over Authentic is refused the same way.

## Light scenes of the levels

These need your own disc, so no test runs them. The unit tests use made up level files.

- Setting up from a disc writes `levels/levelN.light_scene.bin` and `.json` for each story and arcade level, and prints no `no lighting data for` line.
- Setting up twice from one disc writes the same bytes, on every machine.
- Each surface of a room faces into the room.
- Torches and flares are not in a light scene. The game queues them anew every frame, so no level file holds them.
- Lights of props that the level setup places are not in a light scene, and Map Maker levels get none.
