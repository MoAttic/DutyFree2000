# SPDX-License-Identifier: GPL-3.0-or-later
include(cmake/codecs.cmake)
if(ANDROID)
  add_library(dfinstaller SHARED packaging/android/setup.cpp tools/df_ui_extract.cpp
    tools/df_elf.cpp code/qcommon/com_sha256.c)
  target_include_directories(dfinstaller PRIVATE code tools packaging/native "${DF_WORK_DIR}")
  # Shimmy's JNI header belongs to Shimmy, so the lint gate reads it as a system header.
  target_include_directories(dfinstaller SYSTEM PRIVATE "${DF_SHIMMY_DIR}/include")
  target_compile_options(dfinstaller PRIVATE -fvisibility=hidden)
  target_link_options(dfinstaller PRIVATE -Wl,--gc-sections -Wl,--no-undefined -Wl,-z,max-page-size=16384)
  target_link_libraries(dfinstaller PRIVATE df_chd_codecs z)
  return()
endif()

add_executable(dutyfree2000-setup WIN32 packaging/native/setup.cpp
  packaging/native/install.cpp code/qcommon/com_sha256.c)
target_include_directories(dutyfree2000-setup PRIVATE code "${DF_WORK_DIR}")
target_compile_definitions(dutyfree2000-setup PRIVATE DF_GUI_INSTALLER DF_INSTALLER_VERSION="${DF_APP_VERSION}")
target_link_libraries(dutyfree2000-setup PRIVATE df_chd_codecs shimmy)
include(cmake/pack_schema.cmake)
df_pack_schema(dutyfree2000-setup)

if(WIN32)
  if(CMAKE_SIZEOF_VOID_P EQUAL 4)
    set(format pe-i386)
    set(bfd_arch i386)
  else()
    set(format pe-x86-64)
    set(bfd_arch i386:x86-64)
  endif()
  target_sources(dutyfree2000-setup PRIVATE packaging/windows/runtime.cpp)
  target_link_options(dutyfree2000-setup PRIVATE -static -s)
  shimmy_add_win32_manifest_and_icon(TARGET dutyfree2000-setup TITLE "DutyFree2000 Setup"
    VERSION "${DF_APP_VERSION}" ICON_ICO assets/dutyfree2000-installer.ico)
else()
  set(format elf64-x86-64)
  set(bfd_arch i386:x86-64)
  target_sources(dutyfree2000-setup PRIVATE packaging/linux/runtime.cpp)
  target_compile_definitions(dutyfree2000-setup PRIVATE DF_SHIMMY_BUNDLE)
  target_link_options(dutyfree2000-setup PRIVATE -static-libstdc++ -static-libgcc -s -Wl,-z,noexecstack)
endif()

include(cmake/embedded.cmake)
df_embed_icons(dutyfree2000-setup "${CMAKE_CURRENT_SOURCE_DIR}/assets")

# The game binary is stripped before it is packed, so no symbol table travels in an installer or a
# .run, whatever build type produced it.
function(df_stripped_copy out source name)
  set(copy "${CMAKE_CURRENT_BINARY_DIR}/stripped/${name}")
  if(CMAKE_STRIP)
    add_custom_command(OUTPUT "${copy}"
      COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/stripped"
      COMMAND "${CMAKE_COMMAND}" -E copy "${source}" "${copy}"
      COMMAND "${CMAKE_STRIP}" -s "${copy}"
      DEPENDS "${source}" VERBATIM)
    set(${out} "${copy}" PARENT_SCOPE)
  else()
    set(${out} "${source}" PARENT_SCOPE)
  endif()
endfunction()

if(WIN32)
  # The installer carries the game as a compressed stream and unpacks it with plain C at install time.
  df_stripped_copy(df_game_exe "${DF_WORK_DIR}/runtime/dutyfree2000.exe" dutyfree2000.exe)
  shimmy_embed_payload(TARGET dutyfree2000-setup INPUT "${df_game_exe}" NAME dutyfree2000.exe
    SECTION .payload FORMAT ${format} ARCH ${bfd_arch})
  add_custom_target(bundle DEPENDS dutyfree2000-setup
    COMMAND "${CMAKE_COMMAND}" -E copy "$<TARGET_FILE:dutyfree2000-setup>" "${DF_OUTPUT}" VERBATIM)
else()
  include("${DF_SHIMMY_DIR}/cmake/ShimmyRunBundle.cmake")
  df_stripped_copy(df_game_bin "${DF_WORK_DIR}/runtime/dutyfree2000" dutyfree2000)
  shimmy_add_run_bundle(TARGET bundle OUTPUT "${DF_OUTPUT}" INSTALLER dutyfree2000-setup
    GAME_BINARY "${df_game_bin}" GAME_ID dutyfree2000 VERSION "${DF_APP_VERSION}")
endif()
