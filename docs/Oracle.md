# Oracle record

The oracle record compares the guest code and the native functions of one unit on your own disc.

1. Write the function list from the us-2.0 program: `df_tool count-functions --unit joy/joy.c <program> > joy.txt`. Without `--unit` it prints the counts of every unit.
2. In `config.cfg` set `diag_oracle_functions` to the list and `diag_oracle_record` to a new file. Set `g_rngSeed` to any number above 0 and `diag_realtime` to 0.
3. Play the same demo once with `diag_native_promote` 0 and once with 1, into two record files.
4. `diff` the two records. The first line that differs names the function and the call.

A line holds the call number, the name, the address, `a0` to `a3` and `t0` to `t3`, `f12` to `f19`, `v0`, `v1`, `f0`, and the count and hash of the changed bytes. The 16 KiB under the stack pointer are left out, since they are dead frames.

- Only the first 64 calls of each function are recorded, since each record compares all of memory.
- `v0`, `v1` and `f0` of a function that returns nothing hold chance values. Compare the other columns for it.
- A record of a function that another thread interrupted holds the writes of that thread too.
