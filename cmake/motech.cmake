# SPDX-License-Identifier: GPL-3.0-or-later
# The MoTech modules. The game links its runtime modules on every platform. The guard is a host tool for
# the tests, so a cross build and a build without tests leave it out.
include(${CMAKE_CURRENT_LIST_DIR}/motech_source.cmake)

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
add_subdirectory("${DF_MOTECH_TREE}" "${CMAKE_BINARY_DIR}/motech")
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
# Jolt builds through a precompiled header, which ccache cannot cache.
set(CMAKE_DISABLE_PRECOMPILE_HEADERS ON)
foreach(plugin IN ITEMS crt jolt netudp oled_care ozz)
  add_subdirectory("${DF_MOTECH_TREE}/plugins/${plugin}" "${CMAKE_BINARY_DIR}/motech-${plugin}" EXCLUDE_FROM_ALL)
endforeach()
unset(CMAKE_DISABLE_PRECOMPILE_HEADERS)
# The ragdoll tests step the engine for minutes of a match and the picture tests shade every pixel on the
# software device, so a debug build optimizes Jolt and the GPU library and keeps their asserts. A
# sanitizer build has flags of its own.
if(NOT MSVC AND NOT MOTECH_SANITIZE_FLAGS)
  target_compile_options(Jolt PRIVATE $<$<CONFIG:Debug>:-O2>)
  target_compile_options(motech_gpu PRIVATE $<$<CONFIG:Debug>:-O2>)
endif()
if(MOTECH_PROFILE)
  add_subdirectory("${DF_MOTECH_TREE}/plugins/profiler" "${CMAKE_BINARY_DIR}/motech-profiler" EXCLUDE_FROM_ALL)
endif()

# The tracked config names every tree, the profile, the boundary marker and the baseline.
# No command line flag selects a tree.
if(MOTECH_BUILD_GUARD)
  motech_enable_guardrails(CONFIG "${CMAKE_CURRENT_SOURCE_DIR}/tools/motech_guard.cfg")
endif()

# Each unit test alone within 100 ms of processor time, judged by the script MoTech shares.
if(BUILD_TESTING AND NOT CMAKE_CROSSCOMPILING)
  add_custom_target(unit_duration_gate
    COMMAND sh "${DF_MOTECH_TREE}/ci/unit-duration-gate.sh" "${CMAKE_BINARY_DIR}"
    USES_TERMINAL VERBATIM)
endif()
