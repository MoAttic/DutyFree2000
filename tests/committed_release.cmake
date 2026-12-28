# SPDX-License-Identifier: GPL-3.0-or-later
# The release and package files that a test holds rules over, compiled into it, so it opens none.
# A text file is held whole. A PNG is held as its signature and IHDR, the first 24 bytes.
set(_df_release_texts
  .github/workflows/ci.yml .github/workflows/release.yml CMakePresets.json LICENSE README.md
  ci/ci.sh ci/gate.sh ci/verify-dist.sh cmake/install.cmake cmake/installer.cmake cmake/package.cmake
  cmake/package_version.cmake cmake/shimmy.cmake data/versions.json packaging/THIRD_PARTY.txt
  packaging/android/activity.cpp packaging/build.cmake packaging/install-manifest.json
  packaging/linux/app.desktop.in packaging/linux/app.json.in packaging/linux/copyright
  packaging/native/setup.h port.json)
set(_df_release_images
  assets/dutyfree2000-cover.png assets/dutyfree2000-game-icon.png assets/dutyfree2000-title.png)

set(_df_release_entries "")
foreach(path IN LISTS _df_release_texts)
  file(READ "${CMAKE_CURRENT_SOURCE_DIR}/${path}" content)
  string(APPEND _df_release_entries "    {\"${path}\", R\"repo(${content})repo\"},\n")
endforeach()
foreach(path IN LISTS _df_release_images)
  file(READ "${CMAKE_CURRENT_SOURCE_DIR}/${path}" header LIMIT 24 HEX)
  string(REGEX REPLACE "([0-9a-f][0-9a-f])" "\\\\x\\1" header "${header}")
  string(APPEND _df_release_entries "    {\"${path}\", {\"${header}\", 24}},\n")
endforeach()
file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/assets/dutyfree2000-title.png" _df_title_sha256)

set(_df_release_depends ${_df_release_texts} ${_df_release_images})
# pack_schema.cmake already depends on this one, by a path that ninja would list a second time.
list(REMOVE_ITEM _df_release_depends packaging/install-manifest.json)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_df_release_depends})
configure_file(tests/committed_release.h.in "${_df_committed_dir}/committed_release.h" @ONLY)
