# SPDX-License-Identifier: GPL-3.0-or-later
# MoTech at one pinned commit. Only the C23 guardrail binary is built and wired into CTest here.
set(MOTECH_SOURCE_DIR "" CACHE PATH "Explicit local MoTech source tree")
set(MOTECH_GIT_REPOSITORY "https://github.com/MoAttic/MoTech.git" CACHE STRING
    "Where FetchContent gets MoTech when no local tree is found")
set(MOTECH_GIT_TAG "3c620c644b54097680639e119f72e4e2d99a2467")
if(NOT MOTECH_SOURCE_DIR STREQUAL "")
  if(NOT EXISTS "${MOTECH_SOURCE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "MOTECH_SOURCE_DIR has no CMakeLists.txt: ${MOTECH_SOURCE_DIR}")
  endif()
  set(_motech_dir "${MOTECH_SOURCE_DIR}")
endif()

# MoTech reads these as plain variables, so nothing leaks into the cache. The guard is the only
# part built here, and its CTest entry comes from motech_enable_guardrails below.
set(MOTECH_BUILD_TESTS OFF)
set(MOTECH_BUILD_GUARD ON)
set(MOTECH_BUILD_PACK OFF)
set(MOTECH_BUILD_INTERP OFF)
set(MOTECH_BUILD_VIEWPORT OFF)
set(MOTECH_BUILD_UI OFF)
set(MOTECH_BUILD_INPUT OFF)
set(MOTECH_BUILD_PHYSICS OFF)
set(MOTECH_BUILD_NET OFF)
set(MOTECH_BUILD_RENDER OFF)
set(MOTECH_BUILD_AUDIO OFF)
if(_motech_dir)
  add_subdirectory("${_motech_dir}" "${CMAKE_BINARY_DIR}/motech")
else()
  include(FetchContent)
  FetchContent_Declare(motech GIT_REPOSITORY "${MOTECH_GIT_REPOSITORY}" GIT_TAG "${MOTECH_GIT_TAG}")
  FetchContent_MakeAvailable(motech)
endif()

# The tracked config names every tree, the profile, the boundary marker and the baseline.
# No command line flag selects a tree.
motech_enable_guardrails(CONFIG "${CMAKE_CURRENT_SOURCE_DIR}/tools/motech_guard.cfg")
