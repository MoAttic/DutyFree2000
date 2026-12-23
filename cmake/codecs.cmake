# SPDX-License-Identifier: GPL-3.0-or-later
# The vendored LZMA and deflate decoders. They build without the lint gate.
include_guard(GLOBAL)

add_library(df_chd_codecs STATIC
  packaging/native/codecs/LzmaDec.c
  packaging/native/codecs/puff.c)
target_include_directories(df_chd_codecs PUBLIC packaging/native)
if(ANDROID)
  # The decoders are linked into the installer library, which exports only its JNI entry points.
  set_target_properties(df_chd_codecs PROPERTIES C_VISIBILITY_PRESET hidden)
endif()
