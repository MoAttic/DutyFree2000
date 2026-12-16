# SPDX-License-Identifier: GPL-3.0-or-later
add_library(dfs_ui STATIC
  code/ui/ui_options.cpp code/ui/ui_archive.cpp code/ui/ui_button_icons.cpp code/ui/ui_steel_caps.cpp
  code/ui/ui_font.cpp code/ui/ui_draw.cpp)
dfs_house(dfs_ui)
target_link_libraries(dfs_ui PUBLIC dfs_client)
if(TARGET PkgConfig::SDL2)
  target_sources(dfs_ui PRIVATE code/ui/ui_input.cpp)
endif()

add_library(dfs_options STATIC code/ui/options_store.cpp)
dfs_house(dfs_options)
target_link_libraries(dfs_options PUBLIC dfs_qcommon dfs_ui PRIVATE nlohmann_json::nlohmann_json)
