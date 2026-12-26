# SPDX-License-Identifier: GPL-3.0-or-later
# CMake's FetchContent puts the sources and the build folder of a dependency under one base folder.
# Build trees share the sources through FETCHCONTENT_BASE_DIR, but the objects of one must never serve
# another, so every declaration, MoTech's too, gets its build folder inside its own tree. This stands
# in front of CMake's module on CMAKE_MODULE_PATH: that module redefines its functions at every
# include, so the override is laid again each time.
include("${CMAKE_ROOT}/Modules/FetchContent.cmake")
function(FetchContent_Declare name)
  string(TOLOWER "${name}" lower)
  _FetchContent_Declare(${name} ${ARGN} BINARY_DIR "${CMAKE_BINARY_DIR}/_deps/${lower}-build")
endfunction()
