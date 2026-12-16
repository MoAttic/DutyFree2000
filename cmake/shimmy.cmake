# SPDX-License-Identifier: GPL-3.0-or-later
set(DF_SHIMMY_DIR "" CACHE PATH "Local Shimmy checkout for offline builds")
if(NOT DF_SHIMMY_DIR)
  include(FetchContent)
  FetchContent_Declare(shimmy
    GIT_REPOSITORY https://github.com/MoAttic/Shimmy.git
    GIT_TAG b5f9006f8bdbb4199b6637813b5e904e281b8148
    SOURCE_SUBDIR src)
  FetchContent_MakeAvailable(shimmy)
  set(DF_SHIMMY_DIR "${shimmy_SOURCE_DIR}")
endif()
if(NOT EXISTS "${DF_SHIMMY_DIR}/include/shimmy/shimmy.h")
  message(FATAL_ERROR "Missing Shimmy headers. Set DF_SHIMMY_DIR to the checkout.")
endif()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/shimmy-path.txt" "${DF_SHIMMY_DIR}")
if(NOT ANDROID)
  add_library(df_shimmy STATIC)
  target_include_directories(df_shimmy PUBLIC "${DF_SHIMMY_DIR}/include")
  foreach(unit IN ITEMS desktop render version wizard)
    target_sources(df_shimmy PRIVATE "${DF_SHIMMY_DIR}/src/shimmy_${unit}.c")
  endforeach()
  # The pinned wizard compares prerelease numbers lexically. Use the port's SemVer ordering.
  set_source_files_properties("${DF_SHIMMY_DIR}/src/shimmy_wizard.c" PROPERTIES
    COMPILE_DEFINITIONS "shimmy_compare_versions=df_compare_versions")
  target_sources(df_shimmy PRIVATE packaging/native/version.cpp)
  if(WIN32)
    target_sources(df_shimmy PRIVATE "${DF_SHIMMY_DIR}/src/shimmy_win32.c")
  else()
    target_sources(df_shimmy PRIVATE "${DF_SHIMMY_DIR}/src/shimmy_linux_x11.c")
  endif()
endif()
