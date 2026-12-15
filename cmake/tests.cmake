# SPDX-License-Identifier: GPL-3.0-or-later
add_executable(repo_hygiene_test tests/repo_hygiene_test.cpp)
dfs_house(repo_hygiene_test)
add_test(NAME repo_hygiene COMMAND repo_hygiene_test
         WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")

add_test(NAME check_promoted COMMAND df_check_promoted
         "${CMAKE_CURRENT_SOURCE_DIR}/data/promoted.tsv"
         --data-dir "${CMAKE_CURRENT_SOURCE_DIR}/data")

function(dfs_tool_test name)
  add_executable(${name}_test tests/${name}_test.cpp)
  dfs_house(${name}_test)
  target_compile_options(${name}_test PRIVATE -UNDEBUG)
  target_link_libraries(${name}_test PRIVATE df_tools nlohmann_json::nlohmann_json ZLIB::ZLIB)
  add_test(NAME ${name} COMMAND ${name}_test ${ARGN})
endfunction()

dfs_tool_test(port "${CMAKE_CURRENT_SOURCE_DIR}")
dfs_tool_test(promoted_manifest "${CMAKE_CURRENT_SOURCE_DIR}")
dfs_tool_test(recomp)
dfs_tool_test(ui_extract)
dfs_tool_test(vu1_gen)
dfs_tool_test(setup_version "${CMAKE_CURRENT_SOURCE_DIR}")
dfs_tool_test(installer "${CMAKE_CURRENT_SOURCE_DIR}")

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  dfs_tool_test(packaging "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}")
endif()

foreach(test IN ITEMS audio_lifecycle core game_api game_promote client ui_assets renderer frame_pacing)
  add_executable(${test}_test tests/${test}_test.cpp)
  dfs_house(${test}_test)
  target_compile_options(${test}_test PRIVATE -UNDEBUG)
  add_test(NAME ${test} COMMAND ${test}_test)
endforeach()
target_include_directories(audio_lifecycle_test PRIVATE code)
target_link_libraries(core_test PRIVATE dfs_qcommon)
target_link_libraries(game_api_test PRIVATE dfs_shim)
target_sources(game_promote_test PRIVATE tests/game_native.c)
target_link_libraries(game_promote_test PRIVATE dfs_shim)

function(native_vectors name source)
  add_executable(${name}_test tests/${source}_test.cpp)
  dfs_house(${name}_test)
  target_compile_options(${name}_test PRIVATE -UNDEBUG)
  target_link_libraries(${name}_test PRIVATE dfs_shim)
  add_test(NAME ${name} COMMAND ${name}_test)
endfunction()
set(elf_vectors collision_queries rotations_stats level_setup match_awards room_transforms
                room_queries characters_paths debug_flags memory_windows weapons_profiles props_doors)
if(TARGET dfs_generated)
  set(user_dir "${TS_GEN}/../../user")
  file(READ "${user_dir}/version.json" version_json)
  string(JSON disc_id GET "${version_json}" disc_id)
endif()

foreach(suite IN ITEMS util matrix_transforms controller ${elf_vectors})
  set(source game_native_${suite})
  native_vectors(${source} ${source})
  if(TARGET dfs_generated)
    set(parity ${source}_parity)
    native_vectors(${parity} ${source})
    target_compile_definitions(${parity}_test PRIVATE WITH_GENERATED_TABLE)
    target_link_libraries(${parity}_test PRIVATE dfs_generated)
    if(suite IN_LIST elf_vectors)
      target_compile_definitions(${parity}_test PRIVATE TEST_ELF="${user_dir}/${disc_id}")
    endif()
  endif()
endforeach()
add_test(NAME game_native_bounds COMMAND game_native_util_test overrun)
set_tests_properties(game_native_bounds PROPERTIES PASS_REGULAR_EXPRESSION "boot-missing: exception 4")

add_executable(boot_test shim/boot/main.cpp tests/boot_guest.cpp)
dfs_house(boot_test)
target_link_libraries(boot_test PRIVATE dfs_shim df_elf)
dfs_tool_test(boot_runner $<TARGET_FILE:boot_test>)
# These fixtures supply small synthetic tables even in versioned builds.
set_tests_properties(game_api game_promote boot_runner PROPERTIES ENVIRONMENT "TS_NATIVE_PROMOTE=0")

target_link_libraries(client_test PRIVATE dfs_client)
target_link_libraries(ui_assets_test PRIVATE dfs_ui)

function(dfs_adapter_test name library)
  add_executable(${name}_test tests/${name}_test.cpp ${ARGN})
  dfs_house(${name}_test)
  target_compile_options(${name}_test PRIVATE -UNDEBUG)
  target_include_directories(${name}_test PRIVATE shim)
  target_link_libraries(${name}_test PRIVATE ${library})
endfunction()

foreach(name IN ITEMS mc mc_format)
  dfs_adapter_test(${name} dfs_shim)
  add_test(NAME ${name} COMMAND ${name}_test "${CMAKE_CURRENT_BINARY_DIR}")
endforeach()

foreach(name IN ITEMS pad options_menu)
  dfs_adapter_test(${name} dfs_options shim/iop/pad.cpp)
endforeach()
dfs_adapter_test(menu_pointer dfs_options)
add_test(NAME menu_pointer COMMAND menu_pointer_test "${CMAKE_CURRENT_BINARY_DIR}/menu-pointer-profile")
dfs_adapter_test(sound dfs_client shim/iop/sound.cpp)
target_compile_definitions(sound_test PRIVATE SOUND_TEST)
foreach(name IN ITEMS mod_ingress cd)
  dfs_adapter_test(${name} dfs_options shim/iop/cd.cpp)
  add_test(NAME ${name} COMMAND ${name}_test "${CMAKE_CURRENT_BINARY_DIR}")
endforeach()
foreach(name IN ITEMS mixer version)
  dfs_adapter_test(${name} dfs_qcommon shim/iop/sound.cpp shim/iop/cd.cpp)
  target_link_libraries(${name}_test PRIVATE dfs_client)
  target_compile_definitions(${name}_test PRIVATE SOUND_TEST)
  add_test(NAME ${name} COMMAND ${name}_test "${CMAKE_CURRENT_BINARY_DIR}")
endforeach()
add_test(NAME pad COMMAND pad_test)
add_test(NAME sound COMMAND sound_test)
add_test(NAME options_menu COMMAND options_menu_test "${CMAKE_CURRENT_BINARY_DIR}")
if(TARGET PkgConfig::SDL2)
  dfs_adapter_test(window_input dfs_renderer)
  target_link_libraries(window_input_test PRIVATE PkgConfig::SDL2)
  add_test(NAME window_input COMMAND window_input_test)
  set_tests_properties(window_input PROPERTIES ENVIRONMENT "SDL_VIDEODRIVER=dummy")
endif()

add_executable(vu1_test tests/vu1_test.cpp shim/vu/vu1.cpp shim/vu/vu1_compiled.cpp)
dfs_house(vu1_test)
target_compile_options(vu1_test PRIVATE -UNDEBUG -msse4.1)
target_compile_definitions(vu1_test PRIVATE VU1_NO_SHIM)
target_include_directories(vu1_test PRIVATE shim)
add_test(NAME vu1 COMMAND vu1_test)

add_custom_command(
  OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/vu1_synthetic.bin"
  COMMAND vu1_gen_test "${CMAKE_CURRENT_BINARY_DIR}/vu1_synthetic.bin"
  DEPENDS vu1_gen_test
  VERBATIM)
add_custom_command(
  OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/vu1_synthetic_generated.inc"
  COMMAND df_tool vu1-recomp --image "${CMAKE_CURRENT_BINARY_DIR}/vu1_synthetic.bin"
          "${CMAKE_CURRENT_BINARY_DIR}/vu1_synthetic_generated.inc"
  DEPENDS df_tool "${CMAKE_CURRENT_BINARY_DIR}/vu1_synthetic.bin"
  VERBATIM)
add_executable(vu1_recomp_test tests/vu1_recomp_test.cpp shim/vu/vu1.cpp shim/vu/vu1_compiled.cpp
               "${CMAKE_CURRENT_BINARY_DIR}/vu1_synthetic_generated.inc")
dfs_house(vu1_recomp_test)
target_compile_options(vu1_recomp_test PRIVATE -UNDEBUG -msse4.1 -fno-strict-aliasing)
target_compile_definitions(vu1_recomp_test PRIVATE TS_VU1_GENERATED="vu1_synthetic_generated.inc")
target_include_directories(vu1_recomp_test PRIVATE shim code code/game "${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME vu1_recomp COMMAND vu1_recomp_test synthetic)

target_link_libraries(renderer_test PRIVATE dfs_renderer)
target_link_libraries(frame_pacing_test PRIVATE dfs_renderer)
foreach(name IN ITEMS display gs_draw)
  dfs_adapter_test(${name} dfs_shim)
  add_test(NAME ${name} COMMAND ${name}_test)
endforeach()
dfs_tool_test(capture $<TARGET_FILE:display_test>)

if(TARGET dfs_standalone)
  add_executable(r5900_interp_test tests/r5900_interp_test.cpp)
  target_link_libraries(r5900_interp_test PRIVATE dfs_standalone)
  target_compile_options(r5900_interp_test PRIVATE -UNDEBUG)
  dfs_house(r5900_interp_test)
  add_test(NAME r5900_interp COMMAND r5900_interp_test)
endif()
