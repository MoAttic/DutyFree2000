# SPDX-License-Identifier: GPL-3.0-or-later
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS port.json)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/port.json" manifest)
string(JSON dfs_package GET "${manifest}" install package)

add_executable(dutyfree2000_launcher packaging/linux/launch.cpp)
set_target_properties(dutyfree2000_launcher PROPERTIES OUTPUT_NAME "${dfs_package}-launcher")
target_link_libraries(dutyfree2000_launcher PRIVATE nlohmann_json::nlohmann_json)
dfs_house(dutyfree2000_launcher)

# dutyfree2000 contains locally generated guest code. Distribute only the native launcher.
install(PROGRAMS $<TARGET_FILE:dutyfree2000_launcher> DESTINATION bin RENAME "${dfs_package}")
install(FILES "packaging/linux/${dfs_package}.desktop" DESTINATION share/applications)
install(FILES LICENSE README.md
        DESTINATION "share/doc/${dfs_package}")
