# SPDX-License-Identifier: GPL-3.0-or-later

add_library(df_elf STATIC tools/df_elf.cpp)
target_include_directories(df_elf PUBLIC tools)

# The benchmark of the Tiny target. A cross build has it too, since it runs on the board.
add_library(df_tiny STATIC tools/df_tiny_bench.cpp)
target_include_directories(df_tiny PUBLIC tools)
target_link_libraries(df_tiny PUBLIC dfs_sys)
add_executable(df_tiny_bench tools/df_tiny_bench_main.cpp)
target_link_libraries(df_tiny_bench PRIVATE df_tiny)

if(CMAKE_CROSSCOMPILING)
  add_executable(df_check_promoted IMPORTED)
  set_target_properties(df_check_promoted PROPERTIES IMPORTED_LOCATION "${DF_PROMOTER}")
  return()
endif()
find_package(ZLIB REQUIRED)
include(cmake/codecs.cmake)

add_library(df_tools STATIC
  tools/df_versions.cpp
  tools/df_check_promoted.cpp
  tools/df_count.cpp
  tools/df_vu1.cpp
  tools/df_recomp.cpp
  tools/df_ui_extract.cpp
  tools/df_release.cpp)
target_include_directories(df_tools PUBLIC tools code packaging/native)
target_link_libraries(df_tools PUBLIC df_elf dfs_qcommon df_chd_codecs df_p4ck PRIVATE df_shimmy nlohmann_json::nlohmann_json ZLIB::ZLIB)

# The repository hygiene gate. ci/ci.sh builds it alone, so it stands on the standard library.
add_executable(df_hygiene tools/df_hygiene.cpp)
dfs_house(df_hygiene)
add_executable(df_tool tools/df_tool.cpp)
target_link_libraries(df_tool PRIVATE df_tools df_standalone_extractor df_level)
target_compile_definitions(df_tool PRIVATE DF_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")

include(cmake/promoter.cmake)
