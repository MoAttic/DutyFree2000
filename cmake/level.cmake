# SPDX-License-Identifier: GPL-3.0-or-later
# The P4CK and QPM readers of the disc, and the open files, light scenes and albedo textures built from
# them at disc import.
include(${CMAKE_CURRENT_LIST_DIR}/codecs.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/pack_schema.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/vorbis.cmake)
add_library(df_p4ck STATIC code/level/bytes.cpp code/level/p4ck.cpp code/level/png.cpp code/level/qpm.cpp)
target_include_directories(df_p4ck PUBLIC code)
target_link_libraries(df_p4ck PRIVATE df_chd_codecs)

add_library(df_level STATIC
  code/level/level_scene.cpp code/level/level_texture.cpp code/level/level_export.cpp
  code/level/level_light.cpp code/level/level_shade.cpp
  code/level/cloud_textures.cpp code/level/menu_textures.cpp
  code/level/cursor_models.cpp code/level/cursor_obj.cpp code/level/cursor_export.cpp
  code/level/open_export.cpp code/level/open_kinds.cpp code/level/open_pack.cpp
  code/level/pack_file.cpp
  code/level/record_json.cpp code/level/misc_records.cpp code/level/icon_record.cpp
  code/level/sound_wav.cpp code/level/music_ogg.cpp code/level/texture_png.cpp
  code/level/glb.cpp code/level/kept_bytes.cpp code/level/ob_model.cpp code/level/strips.cpp
  code/level/shapes.cpp code/level/shape_open.cpp code/level/shape_close.cpp code/level/redraw.cpp
  code/level/anim_glb.cpp code/level/body_mesh.cpp code/level/body_fit.cpp
  code/level/body_pose.cpp)
target_include_directories(df_level PUBLIC code)
df_pack_schema(df_level)
target_link_libraries(df_level PUBLIC motech_light_scene motech_pack motech_character PRIVATE df_p4ck df_host df_ogg nlohmann_json::nlohmann_json Threads::Threads)
if(ANDROID)
  # Both are linked into the game library, which does not export them.
  set_target_properties(df_p4ck df_level PROPERTIES CXX_VISIBILITY_PRESET hidden)
endif()
