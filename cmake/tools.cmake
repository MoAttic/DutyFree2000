# SPDX-License-Identifier: GPL-3.0-or-later

add_library(df_elf STATIC tools/df_elf.cpp)
target_include_directories(df_elf PUBLIC tools)
dfs_house(df_elf)

if(CMAKE_CROSSCOMPILING)
  add_executable(df_check_promoted IMPORTED)
  set_target_properties(df_check_promoted PROPERTIES IMPORTED_LOCATION "${DF_PROMOTER}")
  return()
endif()
find_package(ZLIB REQUIRED)
add_library(df_tools STATIC
  tools/df_versions.cpp
  tools/df_check_promoted.cpp
  tools/df_vu1.cpp
  tools/df_recomp.cpp
  tools/df_ui_extract.cpp
  tools/df_release.cpp)
target_include_directories(df_tools PUBLIC tools code)
target_link_libraries(df_tools PUBLIC df_elf dfs_qcommon PRIVATE nlohmann_json::nlohmann_json ZLIB::ZLIB)
dfs_house(df_tools)

add_executable(df_tool tools/df_tool.cpp)
target_link_libraries(df_tool PRIVATE df_tools)
target_compile_definitions(df_tool PRIVATE DF_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
dfs_house(df_tool)

add_executable(df_check_promoted tools/df_check_promoted.cpp)
target_compile_definitions(df_check_promoted PRIVATE DF_CHECK_PROMOTED_MAIN)
target_link_libraries(df_check_promoted PRIVATE nlohmann_json::nlohmann_json)
dfs_house(df_check_promoted)
