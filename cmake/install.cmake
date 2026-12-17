# SPDX-License-Identifier: GPL-3.0-or-later
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS port.json)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/port.json" manifest)
string(JSON dfs_package GET "${manifest}" install package)

include(cmake/package_version.cmake)
df_package_version(DF_PACKAGE_VERSION "${DF_APP_VERSION}" "${CMAKE_CURRENT_SOURCE_DIR}" "${DF_PACKAGE_VERSION}")

add_executable(dutyfree2000_launcher packaging/linux/launch.cpp)
set_target_properties(dutyfree2000_launcher PROPERTIES OUTPUT_NAME "${dfs_package}-launcher")
target_link_libraries(dutyfree2000_launcher PRIVATE nlohmann_json::nlohmann_json)
dfs_house(dutyfree2000_launcher)

set(CMAKE_INSTALL_DEFAULT_DIRECTORY_PERMISSIONS
  OWNER_READ OWNER_WRITE OWNER_EXECUTE
  GROUP_READ GROUP_EXECUTE
  WORLD_READ WORLD_EXECUTE)

set(_df_pkg_dir "${CMAKE_CURRENT_BINARY_DIR}/package")
file(MAKE_DIRECTORY "${_df_pkg_dir}")
file(WRITE "${_df_pkg_dir}/VERSION" "${DF_PACKAGE_VERSION}\n")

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
install(FILES "${_df_pkg_dir}/VERSION" LICENSE README.md
  DESTINATION "${_df_prog_deb}" COMPONENT deb)
install(FILES "packaging/linux/${dfs_package}.desktop"
  DESTINATION share/applications COMPONENT deb)
install(FILES "assets/${dfs_package}-game-icon.png"
  DESTINATION share/icons/hicolor/1024x1024/apps RENAME "${dfs_package}.png" COMPONENT deb)
install(FILES "assets/${dfs_package}-game-icon.png"
  DESTINATION share/pixmaps RENAME "${dfs_package}.png" COMPONENT deb)
install(FILES packaging/linux/copyright LICENSE README.md
  DESTINATION "share/doc/${dfs_package}" COMPONENT deb)
