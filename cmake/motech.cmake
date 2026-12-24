# SPDX-License-Identifier: GPL-3.0-or-later
# MoTech at one pinned commit. The game links its runtime modules on every platform. The guard is a
# host tool for the tests, so a cross build and a build without tests leave it out.
set(MOTECH_SOURCE_DIR "" CACHE PATH "Explicit local MoTech source tree")
set(MOTECH_GIT_REPOSITORY "https://github.com/MoAttic/MoTech.git" CACHE STRING
    "Where FetchContent gets MoTech when no local tree is found")
set(MOTECH_GIT_TAG "d9c215f9a94914e897958d6044790969eef7ac84")
if(NOT MOTECH_SOURCE_DIR STREQUAL "")
  if(NOT EXISTS "${MOTECH_SOURCE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "MOTECH_SOURCE_DIR has no CMakeLists.txt: ${MOTECH_SOURCE_DIR}")
  endif()
  set(_motech_dir "${MOTECH_SOURCE_DIR}")
endif()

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
  FetchContent_MakeAvailable(motech)
  set(_motech_dir "${motech_SOURCE_DIR}")
endif()
# The physics and the network of the game are plugins of the same MoTech tree. Set
# FETCHCONTENT_SOURCE_DIR_JOLTPHYSICS to a local copy of the physics engine to build offline.
if(FETCHCONTENT_FULLY_DISCONNECTED AND NOT FETCHCONTENT_SOURCE_DIR_JOLTPHYSICS)
  message(FATAL_ERROR "An offline build needs FETCHCONTENT_SOURCE_DIR_JOLTPHYSICS, which ci/ci.sh reads from DF_JOLT_DIR")
endif()
foreach(plugin IN ITEMS jolt netudp)
  add_subdirectory("${_motech_dir}/plugins/${plugin}" "${CMAKE_BINARY_DIR}/motech-${plugin}" EXCLUDE_FROM_ALL)
endforeach()

# MinGW and the oldest Android this game supports lack some calls the core makes.
if(WIN32 OR ANDROID)
  target_compile_options(motech_core PRIVATE
    "SHELL:-include \"${CMAKE_CURRENT_LIST_DIR}/motech_host.h\"")
endif()
if(ANDROID)
  target_compile_options(motech_netudp PRIVATE
    "SHELL:-include \"${CMAKE_CURRENT_LIST_DIR}/motech_host.h\"")
endif()
# The MinGW isinf and isfinite macros narrow a double in a branch they never take.
if(WIN32)
  target_compile_options(motech_flags INTERFACE -Wno-float-conversion)
endif()

# The tracked config names every tree, the profile, the boundary marker and the baseline.
# No command line flag selects a tree.
if(MOTECH_BUILD_GUARD)
  motech_enable_guardrails(CONFIG "${CMAKE_CURRENT_SOURCE_DIR}/tools/motech_guard.cfg")
endif()
