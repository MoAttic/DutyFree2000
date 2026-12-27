# SPDX-License-Identifier: GPL-3.0-or-later
# The vendored LZMA and deflate decoders. They build without the lint gate.
include_guard(GLOBAL)

add_library(df_chd_codecs STATIC
  packaging/native/codecs/LzmaDec.c
  packaging/native/codecs/puff.c)
target_include_directories(df_chd_codecs PUBLIC packaging/native)
# The host file seam of the CHD and disc readers, which the lint gate does read.
add_library(df_host STATIC packaging/native/host.cpp)
target_include_directories(df_host PUBLIC packaging/native)
target_link_libraries(df_chd_codecs PUBLIC df_host)
if(ANDROID)
  # The decoders are linked into the installer library, which exports only its JNI entry points.
  set_target_properties(df_chd_codecs PROPERTIES C_VISIBILITY_PRESET hidden)
  set_target_properties(df_host PROPERTIES CXX_VISIBILITY_PRESET hidden)
endif()
