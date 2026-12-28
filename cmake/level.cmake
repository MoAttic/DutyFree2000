# SPDX-License-Identifier: GPL-3.0-or-later
# The P4CK reader of the disc packs, and the light scenes built from them at disc import.
include(${CMAKE_CURRENT_LIST_DIR}/codecs.cmake)
add_library(df_p4ck STATIC code/level/p4ck.cpp)
target_include_directories(df_p4ck PUBLIC code)
target_link_libraries(df_p4ck PRIVATE df_chd_codecs)

add_library(df_level STATIC code/level/level_scene.cpp code/level/level_export.cpp)
target_include_directories(df_level PUBLIC code)
target_link_libraries(df_level PUBLIC motech_light_scene PRIVATE df_p4ck df_host)
if(ANDROID)
  # Both are linked into the game library, which does not export them.
  set_target_properties(df_p4ck df_level PROPERTIES CXX_VISIBILITY_PRESET hidden)
endif()
