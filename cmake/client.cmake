# SPDX-License-Identifier: GPL-3.0-or-later
add_library(dfs_client STATIC
  code/client/in_controllers.cpp code/client/in_bindings.cpp code/client/in_events.cpp code/client/in_gyro.cpp code/client/in_look.cpp code/client/in_pointer.cpp
  code/client/snd_voices.cpp code/client/snd_mix.cpp)
target_include_directories(dfs_client PUBLIC code)
target_link_libraries(dfs_client PUBLIC dfs_sys df_ogg motech_audio motech_gyro motech_input motech_look motech_pointer motech_seat motech_ui)
