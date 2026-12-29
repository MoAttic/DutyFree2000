# SPDX-License-Identifier: GPL-3.0-or-later
# CMake's FetchContent puts the sources and the build folder of a dependency under one base folder.
# Build trees share the sources through FETCHCONTENT_BASE_DIR, but the objects of one must never serve
# another, so every declaration, MoTech's too, gets its build folder inside its own tree. This stands
# in front of CMake's module on CMAKE_MODULE_PATH: that module redefines its functions at every
# include, so the override is laid again each time.
# A source pinned by commit comes from the folder the environment's FETCHCONTENT_BASE_DIR names, when a machine has one.
include("${CMAKE_ROOT}/Modules/FetchContent.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../shared_source.cmake")
function(FetchContent_Declare name)
  string(TOLOWER "${name}" lower)
  string(TOUPPER "${name}" upper)
  if("${FETCHCONTENT_SOURCE_DIR_${upper}}" STREQUAL "")
    df_shared_source(shared df_shared_source_real ${name} ${ARGN})
    if(shared)
      set(FETCHCONTENT_SOURCE_DIR_${upper} "${shared}" PARENT_SCOPE)
    endif()
  endif()
  _FetchContent_Declare(${name} ${ARGN} BINARY_DIR "${CMAKE_BINARY_DIR}/_deps/${lower}-build")
endfunction()
