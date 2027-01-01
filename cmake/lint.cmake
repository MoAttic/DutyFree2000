# SPDX-License-Identifier: GPL-3.0-or-later
# The lint gate. The flags, the bounds traps and the clang-tidy targets are those of the MoTech lint profile,
# and this game adds no flag of its own. A bad array index stops the program, in player builds too.
# The containers of the standard library stop the program in the same way. Test targets stay on dfs_house.
include_guard(GLOBAL)
include(${CMAKE_CURRENT_LIST_DIR}/strict_baseline.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/motech_source.cmake)
include("${DF_MOTECH_TREE}/cmake/MoTechSafety.cmake")

# Every target below takes the profile. A new target joins this list and never the baseline.
set(DFS_STRICT_TARGETS dfs_report dfs_sys dfs_renderer dfs_client dfs_ui dfs_qcommon dfs_shim dfs_standalone dfs_game df_tools df_tool df_tiny df_tiny_bench
  df_elf df_check_promoted dfs_options df_standalone_extractor df_p4ck df_level df_ogg dutyfree2000 dutyfree2000_launcher
  dutyfree2000-setup df_host)

# The code of a player build that runs in a match: the game, its shim, its host and the two C++ plugins of MoTech.
set(DFS_TRAP_PROVEN dfs_game dfs_shim dfs_client dfs_renderer motech_jolt motech_ozz)

# What clang-tidy reads. The other files need Android, Windows or the payload of a package to compile.
set(DFS_TIDY_FILES code shim tools packaging/native/install.cpp packaging/native/ui_strings.cpp packaging/native/host.cpp
  ":(exclude)code/sys/sys_android.cpp" ":(exclude)code/sys/sys_egl.cpp")

# Put the profile into every strict target that exists. A build with the guard also gets the targets
# motech_tidy_fast, motech_tidy_changed and motech_tidy_full. Call it once, after every target is defined.
function(dfs_apply_lint)
  foreach(target IN LISTS DFS_STRICT_TARGETS)
    if(NOT TARGET ${target})
      continue()
    endif()
    if(target IN_LIST DFS_STRICT_BASELINE)
      message(FATAL_ERROR "${target} is both strict and in cmake/strict_baseline.cmake")
    endif()
    # A cross build imports the host built promoter, which has nothing to compile here.
    get_target_property(imported ${target} IMPORTED)
    if(imported)
      continue()
    endif()
    motech_lint_profile(TARGET ${target} TIER 0)
  endforeach()
  if(TARGET motech_guard)
    motech_lint_profile(TIER 2 CONFIG "${CMAKE_CURRENT_SOURCE_DIR}/tools/motech_guard.cfg"
                        DIRS ${DFS_TIDY_FILES})
  endif()
endfunction()

# Test that a bad index stops each proven target, with the very flags it compiles with. Call it after dfs_apply_lint.
function(dfs_prove_traps)
  foreach(target IN LISTS DFS_TRAP_PROVEN)
    motech_lint_trap_proof(${target})
  endforeach()
endfunction()
