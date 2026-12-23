# SPDX-License-Identifier: GPL-3.0-or-later
# Targets that still build on the house flags instead of dfs_flags_strict. This list only shrinks.
# The hygiene test compares it with the committed version and fails on any new entry.
set(DFS_STRICT_BASELINE
  dfs_shim
  dfs_game
  dfs_standalone
)
