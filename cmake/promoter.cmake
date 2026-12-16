# SPDX-License-Identifier: GPL-3.0-or-later
add_executable(df_check_promoted tools/df_check_promoted.cpp)
target_compile_definitions(df_check_promoted PRIVATE DF_CHECK_PROMOTED_MAIN)
target_link_libraries(df_check_promoted PRIVATE nlohmann_json::nlohmann_json)
