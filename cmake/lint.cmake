# SPDX-License-Identifier: GPL-3.0-or-later
# The lint gate. dfs_flags_strict is the MoTech C23 safety set adapted to C++. The strict targets link it
# and run clang-tidy when DF_TIDY is on. Test targets stay on dfs_house.
#   DF_TIDY            run clang-tidy with the tracked .clang-tidy on every strict target
#   DF_TIDY_COMMAND    the clang-tidy program, found on the path by default
include_guard(GLOBAL)
include(${CMAKE_CURRENT_LIST_DIR}/strict_baseline.cmake)

option(DF_TIDY "Run clang-tidy on the strict targets" OFF)
set(DF_TIDY_COMMAND "clang-tidy" CACHE STRING "The clang-tidy program")

# Every target below links dfs_flags_strict. A new target joins this list and never the baseline.
set(DFS_STRICT_TARGETS dfs_report dfs_sys dfs_renderer dfs_client dfs_ui dfs_qcommon dfs_shim dfs_standalone dfs_game df_tools df_tool
  df_elf df_check_promoted dfs_options df_standalone_extractor dutyfree2000 dutyfree2000_launcher
  dutyfree2000-setup dfinstaller)

add_library(dfs_flags_strict INTERFACE)
set(_dfs_strict_common
  -Werror -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wshadow -Wnull-dereference
  -Wformat=2 -Wvla -Wmissing-declarations -Wredundant-decls -Wundef -Wdouble-promotion
  -Wswitch-enum -Wcast-qual -Wcast-align -Wwrite-strings -Wimplicit-fallthrough
  -ftrivial-auto-var-init=zero -fstrict-flex-arrays=3)
target_compile_options(dfs_flags_strict INTERFACE
  ${_dfs_strict_common}
  $<$<COMPILE_LANGUAGE:C>:-Wstrict-prototypes>
  $<$<COMPILE_LANGUAGE:C>:-Wmissing-prototypes>
  $<$<COMPILE_LANGUAGE:C>:-Wold-style-definition>
  $<$<COMPILE_LANGUAGE:C>:-Wbad-function-cast>)

# Link the strict flags and the tidy run onto every strict target that exists. Call it once, after
# every target is defined.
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
    target_link_libraries(${target} PRIVATE dfs_flags_strict)
    if(DF_TIDY)
      set_target_properties(${target} PROPERTIES
        C_CLANG_TIDY "${DF_TIDY_COMMAND};--warnings-as-errors=*"
        CXX_CLANG_TIDY "${DF_TIDY_COMMAND};--warnings-as-errors=*")
    endif()
  endforeach()
endfunction()
