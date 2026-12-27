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

## The build's own scripts

- `ci/deps.sh` reads all of `ci/requirements.txt` before it installs anything. A bad tool name stops it, names its line and installs nothing.
- With `SHARED_SOURCES` set, a source pinned by commit is fetched once without its history, and a later build reads it with no repository. A commit nobody has stops the configure and leaves nothing behind.

## Ragdolls

- With as many ragdolls as the world holds lying in one heap, the game goes on stepping. The heap costs too much for a unit test.

## Native functions against the disc

- A promoted native function leaves the same registers, memory and scratchpad as the recompiled guest code it replaces. This needs the program from your own disc, so no test runs it.
