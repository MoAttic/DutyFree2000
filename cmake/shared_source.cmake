# SPDX-License-Identifier: GPL-3.0-or-later
# df_shared_source(<out> <host> <name> [FetchContent_Declare options...]): a source pinned by commit, taken from the
# folder the environment variable FETCHCONTENT_BASE_DIR names. It lies there once as <name>-<commit>, for every build tree of
# the machine, and is only read. The first configure that needs it fetches that one commit without its history. <out>
# is the folder of the source, or empty when the variable is not set, the pin is no full commit or the repository is
# not on https. FetchContent then fetches into the build tree as usual.
# <host> is the prefix of the functions that touch the machine. The build passes df_shared_source_real and the test
# passes its fakes:
#   <host>_has(<out> <folder>)                     whether the folder is there
#   <host>_git(<failed> <why> <folder> <args>...)  runs git in the folder
#   <host>_make(<folder>) and <host>_remove(<folder>)
#   <host>_rename(<result> <from> <to>)            <result> is 0 when the folder was moved
#   <host>_stop(<message>)                         ends the configure
include_guard(GLOBAL)

function(df_shared_source_real_has out folder)
  set(found FALSE)
  if(IS_DIRECTORY "${folder}")
    set(found TRUE)
  endif()
  set(${out} ${found} PARENT_SCOPE)
endfunction()

function(df_shared_source_real_git failed why folder)
  find_package(Git QUIET REQUIRED)
  execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${folder}" ${ARGN} RESULT_VARIABLE result ERROR_VARIABLE error)
  set(${failed} "${result}" PARENT_SCOPE)
  set(${why} "${error}" PARENT_SCOPE)
endfunction()

function(df_shared_source_real_make folder)
  file(MAKE_DIRECTORY "${folder}")
endfunction()

function(df_shared_source_real_remove folder)
  file(REMOVE_RECURSE "${folder}")
endfunction()

function(df_shared_source_real_rename result from to)
  file(RENAME "${from}" "${to}" RESULT renamed)
  set(${result} "${renamed}" PARENT_SCOPE)
endfunction()

function(df_shared_source_real_stop message)
  message(FATAL_ERROR "${message}")
endfunction()

function(df_shared_source out host name)
  cmake_parse_arguments(PARSE_ARGV 3 pin "" "GIT_REPOSITORY;GIT_TAG" "")
  set(${out} "" PARENT_SCOPE)
  string(LENGTH "${pin_GIT_TAG}" length)
  if("$ENV{FETCHCONTENT_BASE_DIR}" STREQUAL "" OR NOT pin_GIT_REPOSITORY MATCHES "^https://"
     OR NOT length EQUAL 40 OR NOT pin_GIT_TAG MATCHES "^[0-9a-f]+$")
    return()
  endif()
  file(TO_CMAKE_PATH "$ENV{FETCHCONTENT_BASE_DIR}" shared)
  set(source "${shared}/${name}-${pin_GIT_TAG}")
  cmake_language(CALL ${host}_has present "${source}")
  if(NOT present)
    if(FETCHCONTENT_FULLY_DISCONNECTED)
      return()
    endif()
    # The commit is fetched beside its place and renamed, so another configure sees nothing or the whole tree.
    string(RANDOM LENGTH 8 suffix)
    set(stage "${shared}/.${name}-${pin_GIT_TAG}.${suffix}")
    cmake_language(CALL ${host}_make "${stage}")
    foreach(step IN ITEMS "init;--quiet" "fetch;--quiet;--depth;1;${pin_GIT_REPOSITORY};${pin_GIT_TAG}"
                          "-c;advice.detachedHead=false;checkout;--quiet;FETCH_HEAD")
      cmake_language(CALL ${host}_git failed why "${stage}" ${step})
      if(failed)
        cmake_language(CALL ${host}_remove "${stage}")
        cmake_language(CALL ${host}_stop "source ${name}: could not fetch ${pin_GIT_TAG} of ${pin_GIT_REPOSITORY}: ${why}")
        return()
      endif()
    endforeach()
    cmake_language(CALL ${host}_rename renamed "${stage}" "${source}")
    if(NOT renamed STREQUAL "0")
      # Another configure was first when the folder is there now. Its tree is the same commit.
      cmake_language(CALL ${host}_remove "${stage}")
      cmake_language(CALL ${host}_has present "${source}")
      if(NOT present)
        cmake_language(CALL ${host}_stop "source ${name}: could not lay ${source}: ${renamed}")
        return()
      endif()
    endif()
  endif()
  set(${out} "${source}" PARENT_SCOPE)
endfunction()
