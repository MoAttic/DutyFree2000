# SPDX-License-Identifier: GPL-3.0-or-later
add_library(dfs_shim STATIC
  shim/shim.h
  shim/ee/guest.h
  shim/ee/ee.cpp shim/ee/ee_mmio.cpp shim/ee/ee_state.h shim/ee/kernel.cpp shim/ee/kernel_trap.cpp shim/ee/kernel_state.h shim/ee/guest_state.cpp shim/ee/rpc.cpp
  shim/gs/gs.cpp shim/gs/gs_display.cpp shim/gs/gs_draw.cpp shim/gs/gs_draw_state.cpp
  shim/gs/gs_native.cpp shim/gs/gs_queue.cpp shim/gs/gs_queue_host.cpp
  shim/boot/game_mod.cpp shim/boot/game_sim.cpp shim/boot/game_bodies.cpp shim/boot/game_match.cpp
  shim/boot/game_corpses.cpp
  shim/boot/game_figure.cpp shim/boot/game_anatomy.cpp shim/boot/game_feet.cpp shim/boot/game_hands.cpp
  shim/boot/game_botplayer.cpp shim/boot/game_look.cpp shim/boot/cast_files.cpp
  shim/boot/game_cast.cpp shim/boot/cast_exit.cpp shim/boot/disc_files.cpp
  shim/boot/game_level.cpp shim/boot/game_demo.cpp shim/boot/game_menu_art.cpp
  shim/boot/game_open_packs.cpp shim/boot/game_text.cpp
  shim/iop/cd.cpp
  shim/vu/vif.cpp shim/ee/guest_libc.cpp ${DFS_VU1_SOURCES})
target_include_directories(dfs_shim PUBLIC shim)
# The text files are laid over the tables that the extractor names.
target_include_directories(dfs_shim PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" packaging/native)
# The GS queue test builds the queue source alone, and the queue names the sys GPU types.
include_directories("${CMAKE_CURRENT_SOURCE_DIR}/code")
if(TS_VU1)
  if(NOT EXISTS "${TS_VU1}")
    message(FATAL_ERROR "TS_VU1 source is missing. Run df_tool setup.")
  endif()
  target_compile_definitions(dfs_shim PRIVATE TS_VU1_GENERATED="${TS_VU1}")
endif()
target_compile_definitions(dfs_shim PUBLIC TS_VERSION="${TS_VERSION}")
if(ANDROID OR CMAKE_SYSTEM_PROCESSOR STREQUAL "aarch64" OR (WIN32 AND CMAKE_SIZEOF_VOID_P EQUAL 4))
  # The vector intrinsics come from the simde headers that the packaging build and ci/tiny.sh copy into DF_HEADERS.
  target_include_directories(dfs_game SYSTEM PUBLIC "${DF_HEADERS}")
else()
  target_compile_options(dfs_shim PUBLIC -msse4.1)
endif()
target_link_libraries(dfs_shim PUBLIC dfs_renderer dfs_game motech_participant motech_rollback motech_physics motech_animation motech_character motech_character_blend motech_session
                      PRIVATE motech_jolt motech_ozz motech_netudp df_elf nlohmann_json::nlohmann_json)
# Every machine of a match computes the same bits, so no two operations fuse into one.
set_source_files_properties(shim/boot/game_bodies.cpp shim/boot/game_figure.cpp shim/boot/game_anatomy.cpp shim/boot/game_feet.cpp shim/boot/game_hands.cpp shim/boot/game_level.cpp PROPERTIES COMPILE_OPTIONS -ffp-contract=off)
