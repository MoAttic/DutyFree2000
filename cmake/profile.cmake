# SPDX-License-Identifier: GPL-3.0-or-later
# Names the targets that a profile build times. The engine is timed by the plugin itself. A source
# whose functions run once for a guest instruction, a vertex, a pixel or a sample is left out, since
# the hooks would cost more than the work. Its time counts for its caller.
motech_profiler_time(dfs_sys)
motech_profiler_time(dfs_qcommon)
motech_profiler_time(dfs_client EXCLUDE code/client/snd_mix.cpp)
motech_profiler_time(dfs_ui)
motech_profiler_time(dfs_renderer EXCLUDE code/renderer/r_gs_gpu_tables.cpp)
motech_profiler_time(dfs_game)
motech_profiler_time(dfs_shim EXCLUDE shim/gs/gs_draw.cpp ${DFS_VU1_SOURCES})
if(TARGET dfs_standalone)
  motech_profiler_time(dfs_standalone EXCLUDE code/game/g_r5900_interp.cpp)
endif()
motech_profiler_time(df_tiny)
motech_profiler_time(df_tiny_bench)
motech_profiler_time(dutyfree2000)
