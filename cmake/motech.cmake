# SPDX-License-Identifier: GPL-3.0-or-later
# MoTech at one pinned commit. The game links its runtime modules on every platform. The guard is a
# host tool for the tests, so a cross build and a build without tests leave it out.
set(MOTECH_SOURCE_DIR "" CACHE PATH "Explicit local MoTech source tree")
set(MOTECH_GIT_REPOSITORY "https://github.com/MoAttic/MoTech.git" CACHE STRING
    "Where FetchContent gets MoTech when no local tree is found")
set(MOTECH_GIT_TAG "f2779c08c1e6fbe563fadbb0d30463090fbc616d")
if(NOT MOTECH_SOURCE_DIR STREQUAL "")
  if(NOT EXISTS "${MOTECH_SOURCE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "MOTECH_SOURCE_DIR has no CMakeLists.txt: ${MOTECH_SOURCE_DIR}")
  endif()
  set(_motech_dir "${MOTECH_SOURCE_DIR}")
endif()

# The profiler. A profile build marks its zones, times its functions with XRay and audits its heap. A
# release never carries any of it, and MoTech refuses the option there.
option(MOTECH_PROFILE "Build with the MoTech profiler, for debug and profile builds" OFF)
set(DF_PROFILE_THRESHOLD 100 CACHE STRING "The instructions from which a function is timed")
if(MOTECH_PROFILE)
  if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "MOTECH_PROFILE needs Clang on Linux")
  endif()
  find_program(DF_LLVM_XRAY NAMES llvm-xray-23 llvm-xray REQUIRED)
  add_compile_options(-fxray-instrument "-fxray-instruction-threshold=${DF_PROFILE_THRESHOLD}"
    "-fxray-attr-list=${CMAKE_CURRENT_LIST_DIR}/profile_never.txt")
  # The audit sees only what this program links, so the C++ library comes in too.
  add_link_options(-static-libstdc++ -static-libgcc)
endif()

# Writes the map that names the timed functions of a program beside it. Nothing without a profiler.
function(dfs_profile_map target)
  if(MOTECH_PROFILE)
    add_custom_command(TARGET ${target} POST_BUILD
      COMMAND "${DF_LLVM_XRAY}" extract --symbolize "$<TARGET_FILE:${target}>" -o "$<TARGET_FILE:${target}>.map"
      VERBATIM)
  endif()
endfunction()

# MoTech reads these as plain variables, so nothing leaks into the cache. Every runtime module
# keeps its default, which is on. The guard CTest entry comes from motech_enable_guardrails below.
set(MOTECH_BUILD_TESTS OFF)
if(BUILD_TESTING AND NOT CMAKE_CROSSCOMPILING)
  set(MOTECH_BUILD_GUARD ON)
else()
  set(MOTECH_BUILD_GUARD OFF)
endif()
if(_motech_dir)
  add_subdirectory("${_motech_dir}" "${CMAKE_BINARY_DIR}/motech")
else()
  include(FetchContent)
  FetchContent_Declare(motech GIT_REPOSITORY "${MOTECH_GIT_REPOSITORY}" GIT_TAG "${MOTECH_GIT_TAG}")
  set(CMAKE_DISABLE_PRECOMPILE_HEADERS ON)
  FetchContent_MakeAvailable(motech)
  unset(CMAKE_DISABLE_PRECOMPILE_HEADERS)
  set(_motech_dir "${motech_SOURCE_DIR}")
endif()
# The physics, the network and the animation of the game are plugins of the same MoTech tree. Set
# FETCHCONTENT_SOURCE_DIR_JOLTPHYSICS and FETCHCONTENT_SOURCE_DIR_OZZ to local copies of the two
# libraries behind them to build offline.
foreach(library IN ITEMS JOLTPHYSICS=DF_JOLT_DIR OZZ=DF_OZZ_DIR)
  string(REPLACE "=" ";" library "${library}")
  list(GET library 0 _df_name)
  list(GET library 1 _df_from)
  if(FETCHCONTENT_FULLY_DISCONNECTED AND NOT FETCHCONTENT_SOURCE_DIR_${_df_name})
    message(FATAL_ERROR "An offline build needs FETCHCONTENT_SOURCE_DIR_${_df_name}, which ci/ci.sh reads from ${_df_from}")
  endif()
endforeach()
foreach(plugin IN ITEMS jolt netudp ozz)
  add_subdirectory("${_motech_dir}/plugins/${plugin}" "${CMAKE_BINARY_DIR}/motech-${plugin}" EXCLUDE_FROM_ALL)
endforeach()
if(MOTECH_PROFILE)
  add_subdirectory("${_motech_dir}/plugins/profiler" "${CMAKE_BINARY_DIR}/motech-profiler" EXCLUDE_FROM_ALL)
endif()

# The tracked config names every tree, the profile, the boundary marker and the baseline.
# No command line flag selects a tree.
if(MOTECH_BUILD_GUARD)
  motech_enable_guardrails(CONFIG "${CMAKE_CURRENT_SOURCE_DIR}/tools/motech_guard.cfg")
endif()
