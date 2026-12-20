# SPDX-License-Identifier: GPL-3.0-or-later
# Build cache rules, after the CakeUnbakeFramework Build-Caching rules. The ThinLTO cache lives in linker.cmake.
include_guard(GLOBAL)

# Keep a heavy third party static dep out of ThinLTO so ccache shares its native objects with non LTO builds.
function(cuf_third_party_no_lto)
  if(CMAKE_C_COMPILER_ID MATCHES "^(Clang|AppleClang)$")
    foreach(target IN LISTS ARGN)
      if(TARGET ${target})
        target_compile_options(${target} PRIVATE -fno-lto)
      endif()
    endforeach()
  endif()
endfunction()

# No precompiled headers around a third party dep, and a revision pinned from its release tag.
macro(cuf_fetch_third_party name)
  set(CMAKE_DISABLE_PRECOMPILE_HEADERS ON)
  FetchContent_MakeAvailable(${name})
  unset(CMAKE_DISABLE_PRECOMPILE_HEADERS)
endmacro()
function(cuf_revision_from_tag out prefix tag)
  string(REGEX REPLACE "^release-" "" version "${tag}")
  set(${out} "${prefix}-${version}-${tag}" PARENT_SCOPE)
endfunction()

# Shared offline pinned deps. With both local checkouts given nothing is fetched, so the configure runs offline.
set(CUF_DEPS_DIR "" CACHE PATH "Shared pinned dependency sources")
if(CUF_DEPS_DIR)
  set(FETCHCONTENT_BASE_DIR "${CUF_DEPS_DIR}" CACHE PATH "" FORCE)
endif()
if(DF_SHIMMY_DIR AND DF_SDL3_DIR)
  set(FETCHCONTENT_FULLY_DISCONNECTED ON CACHE BOOL "Deps come from the pinned local checkouts" FORCE)
endif()

# Shared cache of compiled objects, keyed by compiler, flags and source hash (ccache serves it here).
set(CUF_OBJECT_CACHE "" CACHE PATH "Shared cache of compiled objects, keyed by compiler, flags and source hash")
