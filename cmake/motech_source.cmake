# SPDX-License-Identifier: GPL-3.0-or-later
# The MoTech tree at one pinned commit. Every build reads its lint profile, the promoter and the installer
# too. Only cmake/motech.cmake builds modules from it.
include_guard(GLOBAL)
set(MOTECH_SOURCE_DIR "" CACHE PATH "Explicit local MoTech source tree")
set(MOTECH_GIT_REPOSITORY "https://github.com/MoAttic/MoTech.git" CACHE STRING
    "Where FetchContent gets MoTech when no local tree is found")
set(MOTECH_GIT_TAG "ca15d9e6a26bcc70f3f8ce7fe7e5914b34256e31")
if(NOT MOTECH_SOURCE_DIR STREQUAL "")
  if(NOT EXISTS "${MOTECH_SOURCE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "MOTECH_SOURCE_DIR has no CMakeLists.txt: ${MOTECH_SOURCE_DIR}")
  endif()
  set(DF_MOTECH_TREE "${MOTECH_SOURCE_DIR}")
else()
  include(FetchContent)
  # The cmake folder of MoTech has no CMakeLists.txt, so this fetches the tree and builds nothing.
  FetchContent_Declare(motech GIT_REPOSITORY "${MOTECH_GIT_REPOSITORY}" GIT_TAG "${MOTECH_GIT_TAG}"
    SOURCE_SUBDIR cmake)
  FetchContent_MakeAvailable(motech)
  set(DF_MOTECH_TREE "${motech_SOURCE_DIR}")
endif()
