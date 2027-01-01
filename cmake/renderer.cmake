# SPDX-License-Identifier: GPL-3.0-or-later
add_library(dfs_renderer STATIC
  code/renderer/r_main.cpp code/renderer/r_frame.cpp code/renderer/r_native.cpp code/renderer/r_ui.cpp
  code/renderer/r_gs_gpu.cpp code/renderer/r_gs_gpu_tables.cpp code/renderer/r_gs_gpu_native.cpp
  code/renderer/r_gs_gpu_depth.cpp code/renderer/r_gs_gpu_layout.cpp
  code/renderer/r_gs_gpu_redraw.cpp code/renderer/r_gs_gpu_world.cpp
  code/renderer/r_lighting.cpp code/renderer/r_rooms.cpp
  code/renderer/r_cursor.cpp code/renderer/r_cursor_paint.cpp)
target_link_libraries(dfs_renderer PUBLIC dfs_options dfs_sys motech_light_scene motech_render df_level)
