# SPDX-License-Identifier: GPL-3.0-or-later
add_custom_command(OUTPUT promoted.inc
  COMMAND $<TARGET_FILE:df_check_promoted> "${CMAKE_CURRENT_SOURCE_DIR}/data/promoted.tsv"
          --data-dir "${CMAKE_CURRENT_SOURCE_DIR}/data"
          --emit "${CMAKE_CURRENT_BINARY_DIR}/promoted.inc"
  DEPENDS df_check_promoted data/promoted.tsv data/units.tsv data/versions.json
  VERBATIM)
add_library(dfs_game STATIC code/game/g_promote.cpp code/game/g_util.c code/game/g_rng.c
  code/game/g_math.c code/game/g_rtc.c
  code/game/g_joy.c code/game/g_move.c code/game/g_state.c
  code/game/g_level.c code/game/g_fx.c code/game/g_world.c code/game/g_stats.c
  code/game/g_scene.c code/game/g_scene_native.cpp code/game/g_text_native.cpp
  code/game/g_environment.c code/game/g_environment_native.cpp
  code/game/g_session.c code/game/g_session_native.cpp
  code/game/g_system.c code/game/g_system_native.cpp code/game/g_pages_native.cpp
  code/game/g_inflate.c code/game/g_inflate_native.cpp
  code/game/g_menu.c code/game/g_menu_native.cpp
  code/game/g_actors.c code/game/g_actors_native.cpp
  code/game/g_queries.c code/game/g_queries_native.cpp
  code/game/g_stats_native.cpp code/game/g_world_native.cpp
  code/game/g_demo.cpp code/game/g_demo_native.cpp code/game/g_rooms_native.cpp code/game/g_look_native.cpp
  code/game/g_sound_native.cpp code/game/g_files_native.cpp
  code/game/g_cast_native.cpp code/game/g_oracle.cpp promoted.inc)
target_compile_options(dfs_game PRIVATE -ffp-contract=off)
target_include_directories(dfs_game PUBLIC code/game PRIVATE code "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_definitions(dfs_game PRIVATE TS_VERSION="${TS_VERSION}")
# The MoTech headers are C23.
set_target_properties(dfs_game PROPERTIES C_STANDARD 23 C_STANDARD_REQUIRED ON)
target_link_libraries(dfs_game PUBLIC motech_rng PRIVATE dfs_report motech_audio)
