# SPDX-License-Identifier: GPL-3.0-or-later
# The Ogg and Vorbis libraries, which write the music of the pack at setup and read it in the game. libogg
# is pinned to its release v1.3.6. libvorbis is pinned past v1.3.7 to the commit that stops the shift of a
# negative number in its setup, which the undefined behavior sanitizer reports. Their own build files are not
# used, since those of libvorbis ask for a CMake older than the one a new CMake still accepts. Set
# FETCHCONTENT_SOURCE_DIR_OGG and FETCHCONTENT_SOURCE_DIR_VORBIS to local copies to build offline.
include_guard(GLOBAL)
foreach(library IN ITEMS OGG=DF_OGG_DIR VORBIS=DF_VORBIS_DIR)
  string(REPLACE "=" ";" library "${library}")
  list(GET library 0 _df_name)
  list(GET library 1 _df_from)
  if(FETCHCONTENT_FULLY_DISCONNECTED AND NOT FETCHCONTENT_SOURCE_DIR_${_df_name})
    message(FATAL_ERROR "An offline build needs FETCHCONTENT_SOURCE_DIR_${_df_name}, which ci/ci.sh reads from ${_df_from}")
  endif()
endforeach()
include(FetchContent)
# The folders named here have no CMakeLists.txt, so this fetches the sources and builds nothing.
FetchContent_Declare(ogg GIT_REPOSITORY https://github.com/xiph/ogg.git
  GIT_TAG be05b13e98b048f0b5a0f5fa8ce514d56db5f822 SOURCE_SUBDIR include)
FetchContent_Declare(vorbis GIT_REPOSITORY https://github.com/xiph/vorbis.git
  GIT_TAG 2d79800b6751dddd4b8b4ad50832faa5ae2a00d9 SOURCE_SUBDIR include)
cuf_fetch_third_party(ogg)
cuf_fetch_third_party(vorbis)

# The one header that the configure script of libogg writes. Windows does not read it.
set(_df_ogg_types "${CMAKE_CURRENT_BINARY_DIR}/ogg-types")
file(CONFIGURE OUTPUT "${_df_ogg_types}/ogg/config_types.h" CONTENT [[
#ifndef __CONFIG_TYPES_H__
#define __CONFIG_TYPES_H__
#include <stdint.h>
typedef int16_t ogg_int16_t;
typedef uint16_t ogg_uint16_t;
typedef int32_t ogg_int32_t;
typedef uint32_t ogg_uint32_t;
typedef int64_t ogg_int64_t;
typedef uint64_t ogg_uint64_t;
#endif
]] @ONLY)

add_library(df_vorbis STATIC "${ogg_SOURCE_DIR}/src/bitwise.c" "${ogg_SOURCE_DIR}/src/framing.c")
foreach(name IN ITEMS analysis bitrate block codebook envelope floor0 floor1 info lookup lpc lsp mapping0 mdct psy
        registry res0 sharedbook smallft synthesis vorbisenc vorbisfile window)
  target_sources(df_vorbis PRIVATE "${vorbis_SOURCE_DIR}/lib/${name}.c")
endforeach()
target_include_directories(df_vorbis SYSTEM PUBLIC "${ogg_SOURCE_DIR}/include" "${vorbis_SOURCE_DIR}/include"
  "${_df_ogg_types}")
target_include_directories(df_vorbis PRIVATE "${vorbis_SOURCE_DIR}/lib")
if(NOT MSVC)
  # The tests encode and decode tracks, so a debug build optimizes the codec too.
  target_compile_options(df_vorbis PRIVATE $<$<CONFIG:Debug>:-O2>)
  target_link_libraries(df_vorbis PUBLIC m)
endif()
cuf_third_party_no_lto(df_vorbis)

# The music files of the pack, which the setup writes and the mixer plays.
add_library(df_ogg STATIC code/client/snd_ogg.cpp)
target_include_directories(df_ogg PUBLIC code)
target_link_libraries(df_ogg PRIVATE df_vorbis)
if(ANDROID)
  # Both are linked into the game library, which does not export them.
  set_target_properties(df_vorbis PROPERTIES C_VISIBILITY_PRESET hidden)
  set_target_properties(df_ogg PROPERTIES CXX_VISIBILITY_PRESET hidden)
endif()
