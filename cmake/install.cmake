# SPDX-License-Identifier: GPL-3.0-or-later
if(NOT DEFINED DF_PACKAGING_ROOT OR "${DF_PACKAGING_ROOT}" STREQUAL "")
  set(DF_PACKAGING_ROOT "${CMAKE_CURRENT_SOURCE_DIR}")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${DF_PACKAGING_ROOT}/port.json")
file(READ "${DF_PACKAGING_ROOT}/port.json" manifest)
string(JSON _df_default_package GET "${manifest}" install package)
string(JSON _df_product GET "${manifest}" install product)
string(JSON _df_title GET "${manifest}" install title)

set(DF_PACKAGE_SLUG "${_df_default_package}" CACHE STRING
  "Linux Debian package slug (default dutyfree2000, supports timesplitters)")
if(NOT DF_PACKAGE_SLUG MATCHES "^[a-z0-9][a-z0-9+.-]*$")
  message(FATAL_ERROR "DF_PACKAGE_SLUG must be a valid lowercase Debian package name: '${DF_PACKAGE_SLUG}'")
endif()
set(dfs_package "${DF_PACKAGE_SLUG}")

set(DF_STREAMING_APPS_DIR "$ENV{DF_STREAMING_APPS_DIR}" CACHE STRING
  "Streaming App declaration directory below share, for the deb")
string(STRIP "${DF_STREAMING_APPS_DIR}" _df_streaming_apps_dir)
string(REGEX REPLACE "^/+|/+$" "" _df_streaming_apps_dir "${_df_streaming_apps_dir}")

if(dfs_package STREQUAL "timesplitters")
  set(DF_DESKTOP_NAME "${_df_title}")
else()
  set(DF_DESKTOP_NAME "${_df_product}")
endif()
set(DF_STREAMING_APP_NAME "${_df_title}")

include("${DF_PACKAGING_ROOT}/cmake/package_version.cmake")
df_package_version(DF_PACKAGE_VERSION "${DF_APP_VERSION}" "${DF_PACKAGING_ROOT}" "${DF_PACKAGE_VERSION}")

add_executable(dutyfree2000_launcher "${DF_PACKAGING_ROOT}/packaging/linux/launch.cpp"
  "${DF_PACKAGING_ROOT}/packaging/linux/launch_main.cpp"
  "${DF_PACKAGING_ROOT}/packaging/linux/launch_process.cpp"
  "${DF_PACKAGING_ROOT}/packaging/native/host.cpp")
set_target_properties(dutyfree2000_launcher PROPERTIES OUTPUT_NAME "${dfs_package}-launcher")
target_compile_definitions(dutyfree2000_launcher PRIVATE DF_PACKAGE_SLUG="${dfs_package}")
target_link_libraries(dutyfree2000_launcher PRIVATE nlohmann_json::nlohmann_json)

set(CMAKE_INSTALL_DEFAULT_DIRECTORY_PERMISSIONS
  OWNER_READ OWNER_WRITE OWNER_EXECUTE
  GROUP_READ GROUP_EXECUTE
  WORLD_READ WORLD_EXECUTE)

set(_df_pkg_dir "${CMAKE_CURRENT_BINARY_DIR}/package")
file(MAKE_DIRECTORY "${_df_pkg_dir}")
file(WRITE "${_df_pkg_dir}/VERSION" "${DF_PACKAGE_VERSION}\n")
configure_file("${DF_PACKAGING_ROOT}/packaging/linux/app.desktop.in"
  "${_df_pkg_dir}/${dfs_package}.desktop" @ONLY)

set(_df_prog_deb "lib/games/${dfs_package}")

# Only install the ROM-free standalone binary into system packages, never a locally generated build.
if(TARGET dfs_standalone AND TARGET dutyfree2000)
  install(PROGRAMS $<TARGET_FILE:dutyfree2000>
    DESTINATION "${_df_prog_deb}" RENAME "${dfs_package}" COMPONENT deb)
  install(CODE "
    file(MAKE_DIRECTORY \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/games\")
    file(CHMOD \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/games\"
      PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
    file(CREATE_LINK \"../${_df_prog_deb}/${dfs_package}\"
      \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/games/${dfs_package}\" SYMBOLIC)
  " COMPONENT deb)
endif()

install(PROGRAMS $<TARGET_FILE:dutyfree2000_launcher>
  DESTINATION "${_df_prog_deb}" RENAME launch COMPONENT deb)
install(FILES "${_df_pkg_dir}/VERSION" "${DF_PACKAGING_ROOT}/LICENSE" "${DF_PACKAGING_ROOT}/packaging/THIRD_PARTY.txt" "${DF_PACKAGING_ROOT}/README.md"
  DESTINATION "${_df_prog_deb}" COMPONENT deb)
install(FILES "${_df_pkg_dir}/${dfs_package}.desktop"
  DESTINATION share/applications COMPONENT deb)
install(FILES "${DF_PACKAGING_ROOT}/assets/dutyfree2000-game-icon.png"
  DESTINATION share/icons/hicolor/1024x1024/apps RENAME "${dfs_package}.png" COMPONENT deb)
install(FILES "${DF_PACKAGING_ROOT}/assets/dutyfree2000-game-icon.png"
  DESTINATION share/pixmaps RENAME "${dfs_package}.png" COMPONENT deb)
install(FILES "${DF_PACKAGING_ROOT}/assets/dutyfree2000-cover.png"
  DESTINATION share/pixmaps RENAME "${dfs_package}-cover.png" COMPONENT deb)
if(_df_streaming_apps_dir)
  configure_file("${DF_PACKAGING_ROOT}/packaging/linux/app.json.in"
    "${_df_pkg_dir}/${dfs_package}.json" @ONLY)
  install(FILES "${_df_pkg_dir}/${dfs_package}.json"
    DESTINATION "share/${_df_streaming_apps_dir}" COMPONENT deb)
endif()
install(FILES "${DF_PACKAGING_ROOT}/packaging/linux/copyright" "${DF_PACKAGING_ROOT}/LICENSE" "${DF_PACKAGING_ROOT}/packaging/THIRD_PARTY.txt" "${DF_PACKAGING_ROOT}/README.md"
  DESTINATION "share/doc/${dfs_package}" COMPONENT deb)
