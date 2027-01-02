# SPDX-License-Identifier: GPL-3.0-or-later
# One command writes both, so a target that asks for promoted.inc has the addresses too.
add_custom_command(OUTPUT promoted.inc guest_symbols.h
  COMMAND $<TARGET_FILE:df_check_promoted> "${CMAKE_CURRENT_SOURCE_DIR}/data/promoted.tsv"
          --data-dir "${CMAKE_CURRENT_SOURCE_DIR}/data"
          --emit "${CMAKE_CURRENT_BINARY_DIR}/promoted.inc"
  COMMAND "${CMAKE_COMMAND}" "-DGLOBALS=${CMAKE_CURRENT_SOURCE_DIR}/data/globals.tsv"
          "-DFUNCTIONS=${CMAKE_CURRENT_SOURCE_DIR}/data/promoted.tsv"
          "-DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/guest_symbols.h"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/guest_symbols.cmake"
  DEPENDS df_check_promoted data/promoted.tsv data/globals.tsv data/units.tsv data/versions.json
          cmake/guest_symbols.cmake
  VERBATIM)
add_library(dfs_game STATIC code/game/g_promote.cpp code/game/g_guest.cpp code/game/g_util.c
  code/game/g_rng.c code/game/g_math.c code/game/g_rtc.c code/game/g_joy.c code/game/g_move.c
  code/game/g_state.c code/game/g_level.c code/game/g_fx.c code/game/g_world.c code/game/g_stats.c
  code/game/g_scene.c code/game/g_environment.c code/game/g_session.c code/game/g_system.c
  code/game/g_inflate.c code/game/g_menu.c code/game/g_actors.c code/game/g_queries.c
  code/game/g_demo.cpp code/game/g_oracle.cpp code/game/g_ee_math.cpp
  # What the host adds to several guest units.
  code/game/g_cast_native.cpp code/game/g_look_native.cpp code/game/g_rooms_native.cpp
  code/game/g_joy_input.cpp code/game/g_text_draw.cpp
  # One file for each guest unit.
  code/game/g_anim_native.cpp code/game/g_bg_native.cpp code/game/g_bullet_native.cpp
  code/game/g_cam_native.cpp code/game/g_challenge_native.cpp code/game/g_cheats_native.cpp
  code/game/g_chr_native.cpp code/game/g_crc_native.cpp code/game/g_debugmenu_native.cpp
  code/game/g_decal_native.cpp code/game/g_demo_native.cpp code/game/g_dl_native.cpp
  code/game/g_em_native.cpp code/game/g_enemy_native.cpp code/game/g_file_native.cpp
  code/game/g_front_native.cpp code/game/g_front_mpg_native.cpp code/game/g_frontfx_native.cpp
  code/game/g_frontred_native.cpp code/game/g_game_native.cpp code/game/g_gun_native.cpp
  code/game/g_ilink_native.cpp code/game/g_image_native.cpp code/game/g_imageproc_native.cpp
  code/game/g_inflate_native.cpp code/game/g_ingame_native.cpp code/game/g_joy_native.cpp
  code/game/g_lv_native.cpp code/game/g_lvsetup_native.cpp code/game/g_matrix_native.cpp
  code/game/g_mcard_native.cpp code/game/g_mcseq_native.cpp code/game/g_mem_native.cpp
  code/game/g_memdb_native.cpp code/game/g_misc_native.cpp code/game/g_mm_dialogs_native.cpp
  code/game/g_mm_menus_native.cpp code/game/g_mm_objs_native.cpp code/game/g_music_native.cpp
  code/game/g_ob_native.cpp code/game/g_pad_native.cpp code/game/g_particle_native.cpp
  code/game/g_player_native.cpp code/game/g_preload_native.cpp code/game/g_profile_native.cpp
  code/game/g_prop_native.cpp code/game/g_quaternion_native.cpp
  code/game/g_rnd_native.cpp code/game/g_roomlight_native.cpp code/game/g_rtc_native.cpp
  code/game/g_sceecd_native.cpp code/game/g_signon_native.cpp code/game/g_sound_native.cpp
  code/game/g_special_native.cpp code/game/g_specialfx_native.cpp code/game/g_stats_native.cpp
  code/game/g_text_native.cpp code/game/g_timer_native.cpp code/game/g_timers_native.cpp
  code/game/g_trig_native.cpp code/game/g_unlock_native.cpp code/game/g_window_native.cpp code/game/g_zbtest_native.cpp
  code/game/g_zoombox_native.cpp
  promoted.inc guest_symbols.h)
target_compile_options(dfs_game PRIVATE -ffp-contract=off)
target_include_directories(dfs_game PUBLIC code/game "${CMAKE_CURRENT_BINARY_DIR}" PRIVATE code)
target_compile_definitions(dfs_game PRIVATE TS_VERSION="${TS_VERSION}")
# The MoTech headers are C23.
set_target_properties(dfs_game PROPERTIES C_STANDARD 23 C_STANDARD_REQUIRED ON)
target_link_libraries(dfs_game PUBLIC motech_rng PRIVATE dfs_client dfs_sys dfs_report motech_audio)
