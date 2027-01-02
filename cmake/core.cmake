# SPDX-License-Identifier: GPL-3.0-or-later
find_package(Threads REQUIRED)
include(${CMAKE_CURRENT_LIST_DIR}/lint.cmake)
# The house flags, for the test targets. Production targets are on the strict list in cmake/lint.cmake.
function(dfs_house target)
  target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Werror)
  # The container checks of the lint profile. With them the standard library builds its templates into each
  # object. A test without them would link those of the game, and with them the code that its fakes replace.
  get_property(checks GLOBAL PROPERTY MOTECH_LINT_CXX_DEFINITIONS)
  foreach(check IN LISTS checks)
    target_compile_definitions(${target} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:${check}>")
  endforeach()
endfunction()
# The VU1 interpreter sources, shared by the shim and the VU1 unit tests. The vu1_*.h files hold the
# instruction families and the tables, so only the translation units are listed.
set(DFS_VU1_SOURCES
  shim/vu/vu1.cpp shim/vu/vu1_compiled.cpp shim/vu/vu1_decode.cpp
  shim/vu/vu1_exec.cpp)
# The report writer stands alone, so a target that builds a few sources can link it without sys.
add_library(dfs_report STATIC code/sys/sys_report.c)
target_include_directories(dfs_report PUBLIC code)
add_library(dfs_sys STATIC code/sys/sys_asset.cpp code/sys/sys_audio.cpp code/sys/sys_input.cpp code/sys/sys_core.cpp code/sys/sys_diagnostics.cpp code/sys/sys_disk.cpp code/sys/sys_file.cpp code/sys/sys_frame.cpp code/sys/sys_telemetry.cpp code/sys/sys_threads.cpp code/sys/sys_time.cpp code/sys/sys_viewport.cpp
  code/sys/sys_motech.cpp code/sys/sys_state.cpp code/sys/sys_watch.cpp
  code/sys/sys_display_filters.cpp code/sys/sys_gpu_queue.cpp code/sys/sys_headless.cpp
  code/sys/sys_backdrop.cpp code/sys/sys_menu_art.cpp code/sys/sys_software.cpp code/sys/sys_workers.cpp code/sys/sys_benchmark.cpp
  code/sys/sys_save.cpp
  code/sys/sys_mc_card.cpp code/sys/sys_mc_entry.cpp code/sys/sys_mc_image.cpp code/sys/sys_mc_tree.cpp
  code/sys/sys_mc_volume.cpp)
target_include_directories(dfs_sys PUBLIC code)
# The backdrop makes its smoke texel by texel, so a debug build optimizes it too.
if(NOT MSVC AND NOT MOTECH_SANITIZE_FLAGS)
  set_source_files_properties(code/sys/sys_backdrop.cpp PROPERTIES COMPILE_OPTIONS "$<$<CONFIG:Debug>:-O2>")
endif()
target_link_libraries(dfs_sys PUBLIC dfs_report Threads::Threads motech_audio motech_core motech_frame_limit motech_gpu motech_interp motech_prompt motech_testing motech_viewport PRIVATE motech_crt motech_oled_care shimmy_runtime)
if(WIN32)
  target_link_libraries(dfs_sys PRIVATE shell32 ole32 uuid)
endif()
if(ANDROID)
  target_sources(dfs_sys PRIVATE code/sys/sys_android.cpp code/sys/sys_egl.cpp)
  target_link_libraries(dfs_sys PRIVATE android log aaudio EGL GLESv3)
else()
  target_sources(dfs_sys PRIVATE code/sys/sys_video.cpp code/sys/sys_video_${DF_VIDEO}.cpp)
  target_compile_definitions(dfs_sys PUBLIC TS_WITH_SDL)
  if(DF_VIDEO STREQUAL "software")
    target_compile_definitions(dfs_sys PUBLIC DF_VIDEO_SOFTWARE)
  endif()
endif()

if(CMAKE_CROSSCOMPILING)
  add_library(nlohmann_json::nlohmann_json INTERFACE IMPORTED)
  target_include_directories(nlohmann_json::nlohmann_json INTERFACE "${DF_HEADERS}")
else()
  find_package(nlohmann_json REQUIRED)
endif()
add_library(dfs_qcommon STATIC code/qcommon/com_mod.cpp
  code/qcommon/com_main.cpp code/qcommon/com_cmd.cpp code/qcommon/com_cvar.cpp
  code/qcommon/com_fs.cpp
  code/qcommon/com_pack.cpp code/qcommon/com_demo.cpp code/qcommon/com_cast.cpp)
target_link_libraries(dfs_qcommon PUBLIC dfs_sys motech_core motech_pack motech_character PRIVATE nlohmann_json::nlohmann_json)
