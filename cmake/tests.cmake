# SPDX-License-Identifier: GPL-3.0-or-later
add_executable(repo_hygiene_test tests/repo_hygiene_test.cpp)
dfs_house(repo_hygiene_test)
target_compile_options(repo_hygiene_test PRIVATE -UNDEBUG)
add_test(NAME repo_hygiene COMMAND repo_hygiene_test)

# The build's own CMake scripts are tested on fakes while this configure runs, so no test starts cmake.
include("${CMAKE_CURRENT_SOURCE_DIR}/tests/shared_source_test.cmake")
include("${CMAKE_CURRENT_SOURCE_DIR}/tests/requirements_test.cmake")
# Committed files that a test holds rules over are compiled into it, so it opens nothing.
set(_df_committed_dir "${CMAKE_CURRENT_BINARY_DIR}/committed-files")
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/port.json" _df_port_json)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/data/versions.json" _df_versions_json)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/data/death_clips.tsv" _df_death_clips)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/ci/requirements.txt" _df_requirements)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/tests/generated_branches.inc" _df_generated_branches)
file(GLOB _df_game_headers CONFIGURE_DEPENDS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}"
     "${CMAKE_CURRENT_SOURCE_DIR}/code/*/g_public.h")
set(_df_game_header_folders)
foreach(header IN LISTS _df_game_headers)
  get_filename_component(folder "${header}" DIRECTORY)
  list(APPEND _df_game_header_folders "${folder}")
endforeach()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS port.json data/versions.json data/death_clips.tsv
             tests/generated_branches.inc ci/requirements.txt)
configure_file(tests/committed_files.h.in "${_df_committed_dir}/committed_files.h" @ONLY)
include("${CMAKE_CURRENT_SOURCE_DIR}/tests/committed_release.cmake")

function(dfs_tool_test name)
  add_executable(${name}_test tests/${name}_test.cpp)
  dfs_house(${name}_test)
  target_compile_options(${name}_test PRIVATE -UNDEBUG)
  target_link_libraries(${name}_test PRIVATE df_tools nlohmann_json::nlohmann_json ZLIB::ZLIB)
  add_test(NAME ${name} COMMAND ${name}_test ${ARGN})
endfunction()

dfs_tool_test(port)
target_include_directories(port_test PRIVATE "${_df_committed_dir}")
dfs_tool_test(check_promoted)
dfs_tool_test(count)
dfs_tool_test(ci_requirements)
target_include_directories(ci_requirements_test PRIVATE "${_df_committed_dir}")
dfs_tool_test(vu1_gen)
# The build step that writes the made up VU1 images.
add_executable(vu1_images tests/vu1_images.cpp)
dfs_house(vu1_images)
# The tool tests that read and write files hold every one of them in the fake host.
foreach(name IN ITEMS recomp ui_extract setup_version)
  dfs_tool_test(${name})
  target_sources(${name}_test PRIVATE tests/fakes/fake_host.cpp)
endforeach()
target_include_directories(setup_version_test PRIVATE "${_df_committed_dir}")
# The text files of an edition, from a made up program held in memory.
add_executable(ui_strings_test tests/ui_strings_test.cpp tests/fakes/fake_host.cpp
  packaging/native/ui_strings.cpp)
dfs_house(ui_strings_test)
target_compile_options(ui_strings_test PRIVATE -UNDEBUG)
target_include_directories(ui_strings_test PRIVATE tests packaging/native "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(ui_strings_test PRIVATE df_elf nlohmann_json::nlohmann_json)
add_test(NAME ui_strings COMMAND ui_strings_test)
# Level files and packs made up in memory, so it needs no disc.
add_executable(level_test tests/level_test.cpp tests/fakes/fake_host.cpp)
dfs_house(level_test)
target_compile_options(level_test PRIVATE -UNDEBUG)
target_link_libraries(level_test PRIVATE df_level df_p4ck df_host)
foreach(index RANGE 3)
  add_test(NAME level_${index} COMMAND level_test ${index} 4)
endforeach()
# The open files of the pack, both ways, from made up textures, sounds and packs.
add_executable(open_files_test tests/open_files_test.cpp tests/fakes/fake_host.cpp)
dfs_house(open_files_test)
target_compile_options(open_files_test PRIVATE -UNDEBUG)
target_link_libraries(open_files_test PRIVATE df_level df_p4ck df_host)
foreach(index RANGE 8)
  add_test(NAME open_files_${index} COMMAND open_files_test ${index} 9)
endforeach()
# The records of the game as JSON, both ways, from made up files.
add_executable(records_test tests/records_test.cpp)
dfs_house(records_test)
target_compile_options(records_test PRIVATE -UNDEBUG)
target_link_libraries(records_test PRIVATE df_level nlohmann_json::nlohmann_json)
add_test(NAME records COMMAND records_test)
# The models, levels and animations as glb files, both ways, from made up files.
add_executable(glb_test tests/glb_test.cpp)
dfs_house(glb_test)
target_compile_options(glb_test PRIVATE -UNDEBUG)
target_link_libraries(glb_test PRIVATE df_level df_p4ck nlohmann_json::nlohmann_json)
foreach(index RANGE 3)
  add_test(NAME glb_${index} COMMAND glb_test ${index} 4)
endforeach()
# The release tooling and the package files, with the release folder held in memory.
dfs_tool_test(installer)
target_include_directories(installer_test PRIVATE "${_df_committed_dir}")
target_sources(installer_test PRIVATE tests/fakes/fake_host.cpp)
target_link_libraries(installer_test PRIVATE df_shimmy)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  # The pipes and the child the process runner drains are faked at the system calls.
  target_compile_definitions(installer_test PRIVATE DF_WRAP_PROCESS)
  target_link_options(installer_test PRIVATE
    -Wl,--wrap=close,--wrap=waitpid,--wrap=poll,--wrap=__poll_chk,--wrap=read)
endif()

# Editions whose program is their own key, for the tests of the setup and of the standalone game.
set(_df_synth_dir "${CMAKE_CURRENT_BINARY_DIR}/synthetic-standalone")
file(MAKE_DIRECTORY "${_df_synth_dir}")
string(SHA256 _df_sha_us20 "us-2.0")
string(SHA256 _df_sha_us11 "us-1.1")
string(SHA256 _df_sha_eu "eu")
file(CONFIGURE OUTPUT "${_df_synth_dir}/editions.inc" CONTENT
  "{\"us-2.0\", \"${_df_sha_us20}\", \"SLUS_200.90\"},\n{\"us-1.1\", \"${_df_sha_us11}\", \"SLUS_200.90\"},\n{\"eu\", \"${_df_sha_eu}\", \"SLES_500.78\"},\n")
file(CONFIGURE OUTPUT "${_df_synth_dir}/versions.inc" CONTENT
  "{\"us-2.0\", \"SLUS_200.90\", 6, \"${_df_sha_us20}\", \"{\\\"version\\\":\\\"us-2.0\\\"}\\n\", \"TimeSplitters (USA) (v2.00)\"},\n{\"us-1.1\", \"SLUS_200.90\", 6, \"${_df_sha_us11}\", \"{\\\"version\\\":\\\"us-1.1\\\"}\\n\", \"TimeSplitters (USA) (v1.10)\"},\n{\"eu\", \"SLES_500.78\", 2, \"${_df_sha_eu}\", \"{\\\"version\\\":\\\"eu\\\"}\\n\", \"TimeSplitters (Europe)\"},\n")
file(CONFIGURE OUTPUT "${_df_synth_dir}/assets.inc" CONTENT
  "constexpr unsigned char kReadmeBytes[]{'R'}, kLicenseBytes[]{'L'}, kNoticeBytes[]{'n'};\n")

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  dfs_tool_test(gate_order)
  target_include_directories(gate_order_test PRIVATE "${_df_committed_dir}")
  # The launcher runs inside the test, against a fake host and a fake exec.
  dfs_tool_test(packaging)
  target_sources(packaging_test PRIVATE packaging/linux/launch.cpp tests/fakes/fake_host.cpp)
  target_include_directories(packaging_test PRIVATE packaging/linux "${_df_committed_dir}")

  # The native setup: its own sources, a fake host and a fake Shimmy.
  add_executable(native_setup_test tests/native_setup_test.cpp tests/fakes/fake_host.cpp
    packaging/native/install.cpp packaging/native/program_files.cpp packaging/linux/runtime.cpp)
  dfs_house(native_setup_test)
  target_compile_options(native_setup_test PRIVATE -UNDEBUG)
  target_include_directories(native_setup_test BEFORE PRIVATE "${_df_synth_dir}")
  target_include_directories(native_setup_test PRIVATE code packaging/native "${DF_SHIMMY_DIR}/include")
  target_compile_definitions(native_setup_test PRIVATE
    DF_SHIMMY_BUNDLE DF_INSTALLER_VERSION="0.1.0-beta.2")
  target_link_libraries(native_setup_test PRIVATE df_chd_codecs df_level motech_pack ZLIB::ZLIB)
  foreach(index RANGE 6)
    add_test(NAME native_setup_${index} COMMAND native_setup_test ${index} 7)
  endforeach()

  # The Windows install step, which takes the place of the Linux one, against a faked unpacker.
  add_executable(windows_setup_test tests/windows_setup_test.cpp tests/fakes/fake_host.cpp
    packaging/native/program_files.cpp packaging/windows/runtime.cpp)
  dfs_house(windows_setup_test)
  target_compile_options(windows_setup_test PRIVATE -UNDEBUG)
  target_include_directories(windows_setup_test BEFORE PRIVATE "${_df_synth_dir}")
  target_include_directories(windows_setup_test PRIVATE code packaging/native "${DF_SHIMMY_DIR}/include")
  target_compile_definitions(windows_setup_test PRIVATE DF_INSTALLER_VERSION="0.1.0-beta.2")
  add_test(NAME windows_setup COMMAND windows_setup_test)
endif()

foreach(test IN ITEMS audio_lifecycle resize_redraw audio_clock core core_files game_api game_promote client ui_assets renderer renderer_native native_ui frame_pacing present present_latency time game_rng view room_view interp frame_limit ps2_float capture_cadence)
  add_executable(${test}_test tests/${test}_test.cpp)
  dfs_house(${test}_test)
  target_compile_options(${test}_test PRIVATE -UNDEBUG)
  add_test(NAME ${test} COMMAND ${test}_test)
endforeach()
foreach(test IN ITEMS client renderer_native native_ui)
  add_test(NAME ${test}_heavy COMMAND ${test}_test 0 1 heavy)
endforeach()
target_include_directories(ps2_float_test PRIVATE code)
target_include_directories(audio_lifecycle_test PRIVATE code)
target_include_directories(resize_redraw_test PRIVATE code)
target_include_directories(audio_clock_test PRIVATE code)
# The whole host audio path against a device whose clock the test drives, its cases shared out so
# that each process fits the CPU budget.
add_executable(audio_path_test tests/audio_path_test.cpp)
dfs_house(audio_path_test)
target_compile_options(audio_path_test PRIVATE -UNDEBUG)
target_link_libraries(audio_path_test PRIVATE dfs_client)
foreach(index RANGE 3)
  add_test(NAME audio_path_${index} COMMAND audio_path_test ${index} 4)
endforeach()
# The split of a sound chip voice through the MoTech voice render.
add_executable(voice_render_test tests/voice_render_test.cpp)
dfs_house(voice_render_test)
target_compile_options(voice_render_test PRIVATE -UNDEBUG)
target_link_libraries(voice_render_test PRIVATE dfs_client)
add_test(NAME voice_render COMMAND voice_render_test)
# The lighting seam against light scenes and bakes held in memory.
add_executable(lighting_test tests/lighting_test.cpp)
dfs_house(lighting_test)
target_compile_options(lighting_test PRIVATE -UNDEBUG)
target_link_libraries(lighting_test PRIVATE dfs_renderer)
add_test(NAME lighting COMMAND lighting_test)
# The stream music against a disc held in memory.
add_executable(music_test tests/music_test.cpp)
dfs_house(music_test)
target_compile_options(music_test PRIVATE -UNDEBUG)
target_link_libraries(music_test PRIVATE dfs_client)
add_test(NAME music COMMAND music_test)
if(NOT ANDROID)
  # The output backend of the desktop against a faked SDL, so it links no SDL.
  add_executable(audio_output_test tests/audio_output_test.cpp code/sys/sys_audio.cpp)
  dfs_house(audio_output_test)
  target_compile_options(audio_output_test PRIVATE -UNDEBUG)
  target_compile_definitions(audio_output_test PRIVATE TS_WITH_SDL)
  target_include_directories(audio_output_test PRIVATE code
    "$<TARGET_PROPERTY:SDL3::Headers,INTERFACE_INCLUDE_DIRECTORIES>"
    "$<TARGET_PROPERTY:shimmy_runtime,INTERFACE_INCLUDE_DIRECTORIES>")
  target_link_libraries(audio_output_test PRIVATE motech_audio motech_core)
  add_test(NAME audio_output COMMAND audio_output_test)
endif()
# The support screen of the third boot: its count on a fake disk, its copy, swipe, input and draw.
add_executable(support_screen_test tests/support_screen_test.cpp tests/fakes/fake_disk.cpp)
dfs_house(support_screen_test)
target_compile_options(support_screen_test PRIVATE -UNDEBUG)
target_include_directories(support_screen_test PRIVATE tests code)
target_link_libraries(support_screen_test PRIVATE dfs_ui)
add_test(NAME support_screen COMMAND support_screen_test)
target_link_libraries(core_test PRIVATE dfs_qcommon)
target_link_libraries(core_files_test PRIVATE dfs_qcommon)
target_sources(core_files_test PRIVATE tests/fakes/fake_disk.cpp)
target_link_libraries(game_api_test PRIVATE dfs_shim)
target_sources(game_promote_test PRIVATE tests/game_native.c)
target_link_libraries(game_promote_test PRIVATE dfs_shim)

# The branch calls as the patched PS2Recomp writes them, compiled and linked without a disc.
add_executable(generated_branch_test tests/generated_branch_test.cpp)
dfs_house(generated_branch_test)
target_compile_options(generated_branch_test PRIVATE -UNDEBUG)
target_link_libraries(generated_branch_test PRIVATE dfs_shim df_tools)
target_include_directories(generated_branch_test PRIVATE "${_df_committed_dir}")
add_test(NAME generated_branch COMMAND generated_branch_test)

function(native_vectors name source)
  add_executable(${name}_test tests/${source}_test.cpp)
  dfs_house(${name}_test)
  target_compile_options(${name}_test PRIVATE -UNDEBUG)
  target_link_libraries(${name}_test PRIVATE dfs_shim)
  if(name STREQUAL "game_native_util")
    add_test(NAME ${name} COMMAND ${name}_test)
  else()
    # One unit test per game version, each running its version as a case.
    foreach(version_index RANGE 2)
      add_test(NAME ${name}_${version_index} COMMAND ${name}_test ${version_index} 3)
    endforeach()
  endif()
  # The large vectors run as one more unit test per version, so each process fits the CPU budget.
  if(source MATCHES "^game_native_(memory_windows|saves)$")
    foreach(version_index RANGE 2)
      add_test(NAME ${name}_heavy_${version_index} COMMAND ${name}_test ${version_index} 3 heavy)
    endforeach()
  endif()
endfunction()
set(elf_vectors collision_queries rotations_stats level_setup match_awards room_transforms
                room_queries characters_paths debug_flags memory_windows weapons_profiles props_doors common)
foreach(suite IN ITEMS util matrix_transforms controller sound saves ${elf_vectors})
  native_vectors(game_native_${suite} game_native_${suite})
endforeach()
# The save units run on a card that the fake disk holds.
target_sources(game_native_saves_test PRIVATE tests/fakes/fake_disk.cpp)
add_test(NAME game_native_bounds COMMAND game_native_util_test overrun)
set_tests_properties(game_native_bounds PROPERTIES PASS_REGULAR_EXPRESSION "boot-missing: exception 4")
foreach(address IN ITEMS 70000001 70003fc4 70004000)
  add_test(NAME scratchpad_bounds_${address} COMMAND game_native_util_test ${address})
  set_tests_properties(scratchpad_bounds_${address} PROPERTIES PASS_REGULAR_EXPRESSION "boot-missing: exception 4")
endforeach()

target_link_libraries(client_test PRIVATE dfs_client)
target_link_libraries(ui_assets_test PRIVATE dfs_ui)

function(dfs_adapter_test name library)
  add_executable(${name}_test tests/${name}_test.cpp ${ARGN})
  dfs_house(${name}_test)
  target_compile_options(${name}_test PRIVATE -UNDEBUG)
  target_include_directories(${name}_test PRIVATE shim)
  target_link_libraries(${name}_test PRIVATE ${library})
endfunction()

# A memory card is 8 MiB, so the cases of its tests run as unit tests of their own.
set(dfs_card_cases save_cards=6 mc_format=14)
foreach(spec IN LISTS dfs_card_cases)
  string(REPLACE "=" ";" spec_parts "${spec}")
  list(GET spec_parts 0 name)
  list(GET spec_parts 1 cases)
  dfs_adapter_test(${name} dfs_options tests/fakes/fake_disk.cpp)
  math(EXPR last_case "${cases} - 1")
  foreach(index RANGE ${last_case})
    add_test(NAME ${name}_${index} COMMAND ${name}_test ${index} ${cases})
  endforeach()
endforeach()

foreach(name IN ITEMS pad options_menu)
  dfs_adapter_test(${name} dfs_options)
endforeach()
target_sources(options_menu_test PRIVATE tests/fakes/fake_disk.cpp)
dfs_adapter_test(diagnostics dfs_options tests/fakes/fake_disk.cpp)
add_test(NAME diagnostics COMMAND diagnostics_test)
dfs_adapter_test(menu_pointer dfs_options tests/fakes/fake_disk.cpp)
add_test(NAME menu_pointer COMMAND menu_pointer_test)
dfs_adapter_test(demo dfs_shim tests/fakes/fake_disk.cpp)
add_test(NAME demo COMMAND demo_test)
dfs_adapter_test(mod_ingress dfs_options shim/iop/cd.cpp tests/fakes/fake_disk.cpp)
add_test(NAME mod_ingress COMMAND mod_ingress_test)
dfs_adapter_test(open_packs dfs_shim tests/fakes/fake_disk.cpp)
add_test(NAME open_packs COMMAND open_packs_test)
dfs_adapter_test(game_text dfs_shim tests/fakes/fake_disk.cpp)
target_include_directories(game_text_test PRIVATE tests code packaging/native "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(game_text_test PRIVATE df_elf nlohmann_json::nlohmann_json)
add_test(NAME game_text COMMAND game_text_test)
dfs_adapter_test(cast_files dfs_shim tests/fakes/fake_disk.cpp)
add_test(NAME cast_files COMMAND cast_files_test)
dfs_adapter_test(game_cast dfs_shim tests/fakes/fake_disk.cpp)
add_test(NAME game_cast COMMAND game_cast_test)
dfs_adapter_test(cast_exit dfs_shim tests/fakes/fake_disk.cpp)
add_test(NAME cast_exit COMMAND cast_exit_test)
dfs_adapter_test(body df_level)
add_test(NAME body COMMAND body_test)
dfs_adapter_test(cast dfs_qcommon tests/fakes/fake_disk.cpp)
add_test(NAME cast COMMAND cast_test)
dfs_adapter_test(cd dfs_options shim/iop/cd.cpp tests/fakes/fake_disk.cpp)
add_test(NAME cd COMMAND cd_test)
dfs_adapter_test(user_bucket dfs_options tests/fakes/fake_disk.cpp)
add_test(NAME user_bucket COMMAND user_bucket_test)
dfs_adapter_test(pack dfs_qcommon tests/fakes/fake_disk.cpp)
foreach(name IN ITEMS mixer version)
  dfs_adapter_test(${name} dfs_qcommon shim/iop/cd.cpp)
  target_link_libraries(${name}_test PRIVATE dfs_client)
endforeach()
foreach(name IN ITEMS mixer version)
  target_sources(${name}_test PRIVATE tests/fakes/fake_disk.cpp)
endforeach()
# Each case of the mixer and of the packs runs as a unit test of its own.
foreach(index RANGE 5)
  add_test(NAME mixer_${index} COMMAND mixer_test ${index} 6)
endforeach()
foreach(index RANGE 2)
  add_test(NAME pack_${index} COMMAND pack_test ${index} 3)
endforeach()
add_test(NAME version COMMAND version_test)
add_test(NAME pad COMMAND pad_test)
add_test(NAME options_menu COMMAND options_menu_test)
if(NOT ANDROID AND NOT WIN32)
  # The game and menu input against a faked host at the sys seam.
  dfs_adapter_test(window_input dfs_options tests/fakes/fake_input.cpp)
  add_test(NAME window_input COMMAND window_input_test)
  # The mouse between two ticks, from the pump of the window over the engine to the guest and the picture.
  dfs_adapter_test(late_look dfs_shim tests/fakes/fake_disk.cpp tests/fakes/fake_input.cpp)
  add_test(NAME late_look COMMAND late_look_test)
  # Screen Orientation through the renderer of the player. The window calls are faked at the link.
  dfs_adapter_test(orientation dfs_renderer tests/fakes/fake_disk.cpp)
  target_link_options(orientation_test PRIVATE
    -Wl,--wrap=_ZN3dfs3sys11window_openEv
    -Wl,--wrap=_ZN3dfs3sys11open_windowENS0_4SizeE
    -Wl,--wrap=_ZN3dfs3sys8set_modeB5cxx11ENS0_4SizeEib
    -Wl,--wrap=_ZN3dfs3sys7displayEv
    -Wl,--wrap=_ZN3dfs3sys12save_displayEv
    -Wl,--wrap=_ZN3dfs3sys15restore_displayEv
    -Wl,--wrap=_ZN3dfs3sys9set_vsyncEb)
  add_test(NAME orientation COMMAND orientation_test)
  # The SDL input seam and the SDL window against a faked SDL, so they link no SDL.
  add_executable(input_events_test tests/input_events_test.cpp code/sys/sys_input.cpp
    code/sys/sys_time.cpp)
  target_link_libraries(input_events_test PRIVATE motech_audio motech_core motech_frame_limit
    motech_gpu motech_prompt motech_viewport)
  add_executable(video_test tests/video_test.cpp code/sys/sys_video.cpp code/sys/sys_video_opengl.cpp)
  add_executable(video_software_test tests/video_software_test.cpp code/sys/sys_video_software.cpp)
  target_link_libraries(video_test PRIVATE dfs_sys)
  target_link_libraries(video_software_test PRIVATE dfs_sys)
  foreach(name IN ITEMS input_events video video_software)
    dfs_house(${name}_test)
    target_compile_options(${name}_test PRIVATE -UNDEBUG)
    target_compile_definitions(${name}_test PRIVATE TS_WITH_SDL)
    target_include_directories(${name}_test PRIVATE code tests
      "$<TARGET_PROPERTY:SDL3::Headers,INTERFACE_INCLUDE_DIRECTORIES>"
      "$<TARGET_PROPERTY:shimmy_runtime,INTERFACE_INCLUDE_DIRECTORIES>")
    add_test(NAME ${name} COMMAND ${name}_test)
  endforeach()
endif()

add_executable(vu1_test tests/vu1_test.cpp ${DFS_VU1_SOURCES})
dfs_house(vu1_test)
target_compile_options(vu1_test PRIVATE -UNDEBUG -msse4.1)
target_compile_definitions(vu1_test PRIVATE VU1_NO_SHIM)
target_include_directories(vu1_test PRIVATE shim)
target_link_libraries(vu1_test PRIVATE dfs_report)
add_test(NAME vu1 COMMAND vu1_test)

add_custom_command(
  OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/vu1_synthetic.bin" "${CMAKE_CURRENT_BINARY_DIR}/vu1_loop.bin"
  COMMAND vu1_images "${CMAKE_CURRENT_BINARY_DIR}/vu1_synthetic.bin"
          "${CMAKE_CURRENT_BINARY_DIR}/vu1_loop.bin"
  DEPENDS vu1_images
  VERBATIM)
add_custom_command(
  OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/vu1_synthetic_generated.inc"
  COMMAND df_tool vu1-recomp --image "${CMAKE_CURRENT_BINARY_DIR}/vu1_synthetic.bin"
          --image "${CMAKE_CURRENT_BINARY_DIR}/vu1_loop.bin"
          "${CMAKE_CURRENT_BINARY_DIR}/vu1_synthetic_generated.inc"
  DEPENDS df_tool "${CMAKE_CURRENT_BINARY_DIR}/vu1_synthetic.bin"
          "${CMAKE_CURRENT_BINARY_DIR}/vu1_loop.bin"
  VERBATIM)
add_executable(vu1_recomp_test tests/vu1_recomp_test.cpp ${DFS_VU1_SOURCES}
               "${CMAKE_CURRENT_BINARY_DIR}/vu1_synthetic_generated.inc")
dfs_house(vu1_recomp_test)
target_compile_options(vu1_recomp_test PRIVATE -UNDEBUG -msse4.1)
target_compile_definitions(vu1_recomp_test PRIVATE TS_VU1_GENERATED="vu1_synthetic_generated.inc")
target_include_directories(vu1_recomp_test PRIVATE shim code code/game "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(vu1_recomp_test PRIVATE dfs_report motech_contracts)
add_test(NAME vu1_recomp COMMAND vu1_recomp_test)

target_link_libraries(renderer_test PRIVATE dfs_renderer)
target_sources(renderer_test PRIVATE tests/fakes/fake_disk.cpp)
target_link_libraries(renderer_native_test PRIVATE dfs_renderer)
target_link_libraries(native_ui_test PRIVATE dfs_renderer)
target_link_libraries(frame_pacing_test PRIVATE dfs_renderer)
target_link_libraries(present_test PRIVATE dfs_renderer)
# The present pacing on a fake clock, and the presenter thread before a modelled display.
target_link_libraries(present_latency_test PRIVATE dfs_sys)
target_link_libraries(capture_cadence_test PRIVATE dfs_renderer)
target_sources(capture_cadence_test PRIVATE tests/fakes/fake_disk.cpp)
target_link_libraries(time_test PRIVATE dfs_sys)
target_link_libraries(game_rng_test PRIVATE dfs_game)
target_link_libraries(view_test PRIVATE "$<LINK_GROUP:RESCAN,dfs_shim,dfs_game>")
target_link_libraries(room_view_test PRIVATE "$<LINK_GROUP:RESCAN,dfs_shim,dfs_game>")
target_link_libraries(interp_test PRIVATE dfs_sys)
target_link_libraries(frame_limit_test PRIVATE dfs_renderer)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  add_executable(frame_timing_test tests/frame_timing_test.cpp)
  dfs_house(frame_timing_test)
  target_compile_options(frame_timing_test PRIVATE -UNDEBUG)
  target_link_libraries(frame_timing_test PRIVATE dfs_renderer dfs_sys)
  # The telemetry file is faked at the writer, so nothing reaches a disk.
  target_link_options(frame_timing_test PRIVATE
    -Wl,--wrap=_ZN3dfs3sys12write_atomicERKNSt10filesystem7__cxx114pathESt17basic_string_viewIcSt11char_traitsIcEE)
  add_test(NAME frame_timing COMMAND frame_timing_test)
endif()
# The processor time of the threads by their role.
add_executable(threads_test tests/threads_test.cpp)
dfs_house(threads_test)
target_compile_options(threads_test PRIVATE -UNDEBUG)
target_link_libraries(threads_test PRIVATE dfs_sys)
add_test(NAME threads COMMAND threads_test)
# Nothing of the profiler reaches a build without it.
add_executable(profiler_test tests/profiler_test.cpp)
dfs_house(profiler_test)
target_compile_options(profiler_test PRIVATE -UNDEBUG)
target_link_libraries(profiler_test PRIVATE dfs_sys)
add_test(NAME profiler COMMAND profiler_test)
# What a frame of play sends to the driver, held to a budget. Only a profile build counts it.
if(MOTECH_PROFILE)
  add_executable(render_budget_test tests/render_budget_test.cpp)
  dfs_house(render_budget_test)
  target_compile_options(render_budget_test PRIVATE -UNDEBUG)
  target_include_directories(render_budget_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
  target_link_libraries(render_budget_test PRIVATE df_tiny motech_frame_budget)
  foreach(case IN ITEMS play over)
    add_test(NAME render_budget_${case} COMMAND render_budget_test ${case})
  endforeach()
endif()
# A raster test with many cases runs as several unit tests, each taking an index and a count and
# running its share of the cases inside the budget.
set(dfs_case_groups world_mesh=3)
# The long cases of those tests run as one more unit test.
set(dfs_heavy_cases gs_native gs_texel_lift world_mesh)
foreach(name IN ITEMS display gs_native gs_texel_lift world_mesh)
  dfs_adapter_test(${name} dfs_shim)
  set(groups 1)
  foreach(spec IN LISTS dfs_case_groups)
    if(spec MATCHES "^${name}=([0-9]+)$")
      set(groups ${CMAKE_MATCH_1})
    endif()
  endforeach()
  if(name STREQUAL "display")
    # Each display mode takes a good part of the CPU budget, so each runs as a test of its own.
    foreach(mode IN ITEMS weave frame bob sizes)
      add_test(NAME display_${mode} COMMAND display_test ${mode})
    endforeach()
  elseif(groups EQUAL 1)
    add_test(NAME ${name} COMMAND ${name}_test)
  else()
    math(EXPR last_group "${groups} - 1")
    foreach(index RANGE ${last_group})
      add_test(NAME ${name}_${index} COMMAND ${name}_test ${index} ${groups})
    endforeach()
  endif()
  if(name IN_LIST dfs_heavy_cases)
    add_test(NAME ${name}_heavy COMMAND ${name}_test 0 1 heavy)
  endif()
endforeach()
# The raster queue test defines the host seam and gpu_run_wait_hook itself, so it links neither
# gs_queue_host.cpp nor dfs_sys.
add_executable(gs_queue_test tests/gs_queue_test.cpp shim/gs/gs_queue.cpp)
dfs_house(gs_queue_test)
target_compile_options(gs_queue_test PRIVATE -UNDEBUG)
target_include_directories(gs_queue_test PRIVATE shim)
target_link_libraries(gs_queue_test PRIVATE Threads::Threads motech_prompt dfs_report)
add_test(NAME gs_queue COMMAND gs_queue_test)
dfs_adapter_test(capture dfs_renderer tests/fakes/fake_disk.cpp)
target_link_libraries(capture_test PRIVATE dfs_sys ZLIB::ZLIB)
add_test(NAME capture COMMAND capture_test)

dfs_adapter_test(feet dfs_shim)
target_link_libraries(feet_test PRIVATE motech_conformance)
add_test(NAME feet COMMAND feet_test)

dfs_adapter_test(anatomy dfs_shim)
foreach(index RANGE 10)
  add_test(NAME anatomy_${index} COMMAND anatomy_test ${index} 11)
endforeach()

dfs_adapter_test(hands dfs_shim)
add_test(NAME hands COMMAND hands_test)

dfs_adapter_test(botplayer dfs_shim)
add_test(NAME botplayer COMMAND botplayer_test)

# The mouse look from the counts to the view angles of a made up guest.
dfs_adapter_test(look dfs_shim)
add_test(NAME look COMMAND look_test)

# The controllers and the text of a made up guest, one unit test for each edition.
foreach(name IN ITEMS joy text)
  dfs_adapter_test(${name} dfs_shim)
  foreach(index RANGE 2)
    add_test(NAME ${name}_${index} COMMAND ${name}_test ${index} 3)
  endforeach()
endforeach()

# The files that the host brings to the guest by name, each unit test running its share of the cases.
dfs_adapter_test(host_files dfs_shim)
foreach(index RANGE 8)
  add_test(NAME host_files_${index} COMMAND host_files_test ${index} 9)
endforeach()
dfs_adapter_test(host_cast dfs_shim)
add_test(NAME host_cast COMMAND host_cast_test)
# The oracle record of made up guest functions.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  dfs_adapter_test(oracle dfs_shim)
  add_test(NAME oracle COMMAND oracle_test)
endif()

# Two machines of a match over the simulated network, in both tiers.
dfs_adapter_test(match dfs_shim)
target_link_libraries(match_test PRIVATE motech_net)
add_test(NAME match COMMAND match_test)

# The GPU path: the queue in front of the device, the size and rate matrix, the pictures of GS draws
# on the software device, the bridge and the emitter, the report numbers of the GPU cost and the GL
# device against a faked backend.
foreach(name IN ITEMS backdrop gpu_queue gpu_sizes_rates gs_picture display_extremes display_filters gpu_cost gpu_gl rooms)
  add_executable(${name}_test tests/${name}_test.cpp)
  dfs_house(${name}_test)
  target_compile_options(${name}_test PRIVATE -UNDEBUG)
  target_link_libraries(${name}_test PRIVATE dfs_renderer dfs_sys)
  if(name STREQUAL "backdrop")
    # The pictures of the backdrop take most of the CPU budget, so its cases run as two unit tests, and the
    # four turns of its window as two more.
    foreach(index RANGE 1)
      add_test(NAME ${name}_${index} COMMAND ${name}_test ${index} 2)
      add_test(NAME ${name}_heavy_${index} COMMAND ${name}_test ${index} 2 heavy)
    endforeach()
  else()
    add_test(NAME ${name} COMMAND ${name}_test)
  endif()
endforeach()
# It reads the row rule of the CRT filter to judge the pixels.
target_link_libraries(display_filters_test PRIVATE motech_crt)
# The saved Lighting of a headless run. Its options open once in a process, so each choice is a test.
# Its test names are no target name, so the fake diagnostics are linked here.
add_executable(headless_lighting_test tests/headless_lighting_test.cpp tests/fakes/fake_disk.cpp
  tests/fakes/fake_diagnostics.cpp)
dfs_house(headless_lighting_test)
target_compile_options(headless_lighting_test PRIVATE -UNDEBUG)
target_link_libraries(headless_lighting_test PRIVATE dfs_renderer dfs_sys)
foreach(choice IN ITEMS authentic baked dynamic)
  add_test(NAME headless_lighting_${choice} COMMAND headless_lighting_test ${choice})
endforeach()
# The numbers of a benchmark, the device of a host without a GPU and the scene of the Tiny target.
add_executable(benchmark_test tests/benchmark_test.cpp)
dfs_house(benchmark_test)
target_compile_options(benchmark_test PRIVATE -UNDEBUG)
target_include_directories(benchmark_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(benchmark_test PRIVATE df_tiny)
add_test(NAME benchmark COMMAND benchmark_test)
# The cursors of the menus. Each one is drawn as a unit test of its own.
add_executable(cursor_test tests/cursor_test.cpp)
dfs_house(cursor_test)
target_compile_options(cursor_test PRIVATE -UNDEBUG)
target_link_libraries(cursor_test PRIVATE dfs_renderer dfs_sys)
foreach(index RANGE 3)
  add_test(NAME cursor_${index} COMMAND cursor_test ${index} 4)
endforeach()
foreach(index RANGE 2)
  add_test(NAME gs_picture_heavy_${index} COMMAND gs_picture_test ${index} 3 heavy)
endforeach()
target_link_libraries(gpu_queue_test PRIVATE motech_ui)
set(dfs_gpu_module_tests gs_gpu_bridge=dfs_renderer gs_emit=dfs_shim)
foreach(spec IN LISTS dfs_gpu_module_tests)
  string(REPLACE "=" ";" spec_parts "${spec}")
  list(GET spec_parts 0 name)
  list(GET spec_parts 1 library)
  dfs_adapter_test(${name} ${library})
  add_test(NAME ${name} COMMAND ${name}_test)
endforeach()
foreach(index RANGE 1)
  add_test(NAME gs_gpu_bridge_heavy_${index} COMMAND gs_gpu_bridge_test ${index} 2 heavy)
endforeach()
add_executable(replay_listeners_test tests/replay_listeners_test.cpp)
dfs_house(replay_listeners_test)
target_compile_options(replay_listeners_test PRIVATE -UNDEBUG)
target_link_libraries(replay_listeners_test PRIVATE "$<LINK_GROUP:RESCAN,dfs_shim,dfs_game>")
add_test(NAME replay_listeners COMMAND replay_listeners_test)
add_executable(guest_libc_test tests/guest_libc_test.cpp)
dfs_house(guest_libc_test)
target_compile_options(guest_libc_test PRIVATE -UNDEBUG)
target_link_libraries(guest_libc_test PRIVATE dfs_shim)
add_test(NAME guest_libc COMMAND guest_libc_test)
if(TARGET dfs_standalone)
  foreach(name IN ITEMS r5900_interp guest_state guest_rollback bodies)
    add_executable(${name}_test tests/${name}_test.cpp)
    target_link_libraries(${name}_test PRIVATE dfs_standalone)
    target_compile_options(${name}_test PRIVATE -UNDEBUG)
    dfs_house(${name}_test)
    if(NOT name MATCHES "^(guest_state|guest_rollback|bodies)$")
      add_test(NAME ${name} COMMAND ${name}_test)
    endif()
  endforeach()
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # The function table of the program is in dfs_standalone, which only the kernel in dfs_shim asks for.
    dfs_adapter_test(capture_exit "$<LINK_GROUP:RESCAN,dfs_standalone,dfs_shim>" tests/fakes/fake_disk.cpp)
    # The process exit is faked, so the test sees the field that ended the run.
    target_link_options(capture_exit_test PRIVATE -Wl,--wrap=_Exit)
    add_test(NAME capture_exit COMMAND capture_exit_test)
    # The heap of ragdolls counts its CPU time, and physics threads only add to it.
    target_sources(guest_rollback_test PRIVATE tests/fakes/one_processor.cpp)
    target_link_options(guest_rollback_test PRIVATE
      "LINKER:--wrap=_ZNSt6thread20hardware_concurrencyEv")
  endif()
  # A field wait of a program without an interpreter core, in a process of its own.
  add_test(NAME r5900_field_without_core COMMAND r5900_interp_test field)
  # A jump out of the program ends the run, so it needs a process of its own.
  add_test(NAME r5900_jump_outside COMMAND r5900_interp_test jump)
  set_tests_properties(r5900_jump_outside PROPERTIES PASS_REGULAR_EXPRESSION
    "jump outside the program to 0x00100000 from 0x00200000 \\(instruction 0x01400008")
  # Guest code on a copy of the registers needs a kernel of its own, one for each case.
  foreach(name IN ITEMS interrupt host_call wait)
    add_test(NAME r5900_copied_${name} COMMAND r5900_interp_test copied_${name})
  endforeach()
  # The saved bytes, the replay and the heap of ragdolls each run as a unit test of their own, so
  # each fits the CPU budget.
  foreach(index RANGE 2)
    add_test(NAME guest_rollback_${index} COMMAND guest_rollback_test ${index} 3)
  endforeach()
  # Each case of the ragdolls runs as a unit test of its own.
  target_sources(bodies_test PRIVATE tests/fakes/fake_disk.cpp)
  target_include_directories(bodies_test PRIVATE "${_df_committed_dir}")
  foreach(index RANGE 51)
    add_test(NAME bodies_${index} COMMAND bodies_test ${index} 52)
  endforeach()
  # Each case of the guest state saves the whole guest, so each runs as a unit test of its own.
  target_sources(guest_state_test PRIVATE tests/fakes/fake_disk.cpp)
  foreach(index RANGE 19)
    add_test(NAME guest_state_${index} COMMAND guest_state_test ${index} 20)
  endforeach()
  if(NOT ANDROID)
    foreach(name IN ITEMS standalone_launch standalone_extract)
      add_executable(${name}_test tests/${name}_test.cpp tests/fakes/fake_host.cpp
        shim/boot/standalone.cpp shim/boot/intake.cpp shim/boot/game_packs.cpp)
      dfs_house(${name}_test)
      target_compile_options(${name}_test PRIVATE -UNDEBUG)
      target_include_directories(${name}_test BEFORE PRIVATE "${_df_synth_dir}")
      target_include_directories(${name}_test PRIVATE tests code shim shim/boot packaging/native
        "${CMAKE_CURRENT_BINARY_DIR}" "${DF_SHIMMY_DIR}/include")
      target_compile_definitions(${name}_test PRIVATE DF_PACKAGE_SLUG="timesplitters")
      df_pack_schema(${name}_test)
      target_link_libraries(${name}_test PRIVATE motech_core motech_pack nlohmann_json::nlohmann_json)
      add_test(NAME ${name} COMMAND ${name}_test)
    endforeach()
    # The extraction screen: its pictures, its press and what it reads from a made up disc.
    add_executable(extract_screen_test tests/extract_screen_test.cpp tests/fakes/fake_host.cpp
      shim/boot/extract_view.cpp shim/boot/extract_assets.cpp)
    dfs_house(extract_screen_test)
    target_compile_options(extract_screen_test PRIVATE -UNDEBUG)
    target_include_directories(extract_screen_test PRIVATE tests code shim shim/boot packaging/native
      "$<TARGET_PROPERTY:SDL3::Headers,INTERFACE_INCLUDE_DIRECTORIES>")
    target_link_libraries(extract_screen_test PRIVATE df_level df_p4ck df_host motech_ui)
    add_test(NAME extract_screen COMMAND extract_screen_test)
    # The disc intake of Android, against a faked phone, disc reader and host.
    add_executable(disc_intake_test tests/disc_intake_test.cpp tests/fakes/fake_host.cpp
      shim/boot/intake.cpp packaging/android/disc_intake.cpp)
    dfs_house(disc_intake_test)
    target_compile_options(disc_intake_test PRIVATE -UNDEBUG)
    target_include_directories(disc_intake_test PRIVATE tests code shim shim/boot packaging/android
      packaging/native "${DF_SHIMMY_DIR}/include")
    target_link_libraries(disc_intake_test PRIVATE motech_pack)
    add_test(NAME disc_intake COMMAND disc_intake_test)
  endif()
endif()

# Every test is a unit test. It is pure and mocked, carries the label unit and a 5 second
# ceiling, and arms its own 100 ms CPU budget inside the test.
get_directory_property(dfs_all_tests TESTS)
# Every test that links product code reads the diagnostics through a fake that never touches the
# disk or the environment. The tests of the real diagnostics and the tool tests keep to themselves.
set(dfs_without_fake_diagnostics
  diagnostics repo_hygiene check_promoted ci_requirements port recomp ui_extract
  vu1_gen setup_version installer packaging native_setup windows_setup standalone_launch standalone_extract
  disc_intake ui_strings)
set(dfs_faked_targets)
foreach(test IN LISTS dfs_all_tests)
  set(target ${test}_test)
  if(NOT TARGET ${target} AND test MATCHES "^(.*)_([0-9]+|heavy|sizes|weave|frame|bob)$")
    set(target ${CMAKE_MATCH_1}_test)
  endif()
  string(REGEX REPLACE "_test$" "" name "${target}")
  if(TARGET ${target} AND NOT name IN_LIST dfs_without_fake_diagnostics
     AND NOT target IN_LIST dfs_faked_targets)
    target_sources(${target} PRIVATE tests/fakes/fake_diagnostics.cpp)
    target_include_directories(${target} PRIVATE code)
    list(APPEND dfs_faked_targets ${target})
  endif()
endforeach()
foreach(test IN LISTS dfs_all_tests)
  if(NOT test STREQUAL "motech_guard") # MoTech gives its guard a label and a limit of its own
    set_tests_properties(${test} PROPERTIES LABELS unit TIMEOUT 5)
  endif()
endforeach()

# The thread tests run a whole guest with every thread of the game, so they are no unit tests. They
# carry the label threads and hold no CPU budget. One runs the same fields with one thread and with
# many and compares them. The other runs all threads at once, which the tsan preset watches. The
# linker wraps the start of the raster thread and the processor count, so one program does both.
if(TARGET dfs_standalone AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
  add_library(thread_rig OBJECT tests/fakes/thread_rig.cpp tests/fakes/fake_diagnostics.cpp
    tests/fakes/fake_disk.cpp)
  target_link_libraries(thread_rig PUBLIC dfs_standalone)
  target_include_directories(thread_rig PUBLIC tests)
  foreach(name IN ITEMS thread_parity_test thread_race_test thread_bench)
    add_executable(${name} tests/${name}.cpp)
    target_link_libraries(${name} PRIVATE thread_rig)
    foreach(symbol IN ITEMS _ZN3dfs2gs4host12start_rasterEPFvvE _ZN3dfs2gs4host11join_rasterEv
        _ZN3dfs2gs4host13wait_producerERSt18condition_variableRSt11unique_lockISt5mutexERKSt8functionIFbvEE
        _ZNSt6thread20hardware_concurrencyEv)
      target_link_options(${name} PRIVATE "LINKER:--wrap=${symbol}")
    endforeach()
  endforeach()
  foreach(name IN ITEMS thread_rig thread_parity_test thread_race_test thread_bench)
    dfs_house(${name})
    target_compile_options(${name} PRIVATE -UNDEBUG)
  endforeach()
  add_test(NAME thread_parity COMMAND thread_parity_test)
  add_test(NAME thread_race_stepped COMMAND thread_race_test stepped)
  add_test(NAME thread_race_realtime COMMAND thread_race_test realtime)
  set_tests_properties(thread_parity thread_race_stepped thread_race_realtime
    PROPERTIES LABELS threads TIMEOUT 300)
endif()
# The presenter thread before the modelled display, over runs of 400 ms of the real clock. It is no
# unit test either.
add_test(NAME present_latency_thread COMMAND present_latency_test 400)
set_tests_properties(present_latency_thread PROPERTIES LABELS threads TIMEOUT 300)
