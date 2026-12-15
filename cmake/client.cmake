# SPDX-License-Identifier: GPL-3.0-or-later
add_library(dfs_client STATIC
  code/client/in_controllers.cpp code/client/in_bindings.cpp code/client/in_pointer.cpp
  code/client/snd_voices.cpp code/client/snd_mix.cpp)
dfs_house(dfs_client)
target_include_directories(dfs_client PUBLIC code)
target_link_libraries(dfs_client PUBLIC dfs_sys)
