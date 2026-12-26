# SPDX-License-Identifier: GPL-3.0-or-later
# df_shared_source(<out> <name> [FetchContent_Declare options...]): a source pinned by commit, taken from the folder
# the environment variable SHARED_SOURCES names. It lies there once as <name>-<commit>, for every build tree of the
# machine, and is only read. The first configure that needs it fetches that one commit without its history. <out> is
# the folder of the source, or empty when the variable is not set, the pin is no full commit or the repository is not
# on https. FetchContent then fetches into the build tree as usual.
include_guard(GLOBAL)

function(df_shared_source out name)
  cmake_parse_arguments(PARSE_ARGV 2 pin "" "GIT_REPOSITORY;GIT_TAG" "")
  set(${out} "" PARENT_SCOPE)
  string(LENGTH "${pin_GIT_TAG}" length)
  if("$ENV{SHARED_SOURCES}" STREQUAL "" OR NOT pin_GIT_REPOSITORY MATCHES "^https://"
     OR NOT length EQUAL 40 OR NOT pin_GIT_TAG MATCHES "^[0-9a-f]+$")
    return()
  endif()
  file(TO_CMAKE_PATH "$ENV{SHARED_SOURCES}" shared)
  set(source "${shared}/${name}-${pin_GIT_TAG}")
  if(NOT IS_DIRECTORY "${source}")
    if(FETCHCONTENT_FULLY_DISCONNECTED)
      return()
    endif()
    find_package(Git QUIET REQUIRED)
    # The commit is fetched beside its place and renamed, so another configure sees nothing or the whole tree.
    string(RANDOM LENGTH 8 suffix)
    set(stage "${shared}/.${name}-${pin_GIT_TAG}.${suffix}")
    file(MAKE_DIRECTORY "${stage}")
    foreach(step IN ITEMS "init;--quiet" "fetch;--quiet;--depth;1;${pin_GIT_REPOSITORY};${pin_GIT_TAG}"
                          "-c;advice.detachedHead=false;checkout;--quiet;FETCH_HEAD")
      execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${stage}" ${step} RESULT_VARIABLE failed ERROR_VARIABLE why)
      if(failed)
        file(REMOVE_RECURSE "${stage}")
        message(FATAL_ERROR "source ${name}: could not fetch ${pin_GIT_TAG} of ${pin_GIT_REPOSITORY}: ${why}")
      endif()
    endforeach()
    file(RENAME "${stage}" "${source}" RESULT renamed)
    if(NOT renamed STREQUAL "0")
      # Another configure was first when the folder is there now. Its tree is the same commit.
      file(REMOVE_RECURSE "${stage}")
      if(NOT IS_DIRECTORY "${source}")
        message(FATAL_ERROR "source ${name}: could not lay ${source}: ${renamed}")
      endif()
    endif()
  endif()
  set(${out} "${source}" PARENT_SCOPE)
endfunction()
