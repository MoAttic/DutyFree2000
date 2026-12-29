# SPDX-License-Identifier: GPL-3.0-or-later
# df_shared_source on a fake machine: the folders and the git runs are held here, so no case starts a program or writes
# a file. cmake/tests.cmake includes it, so a failing case stops the configure.
include("${CMAKE_CURRENT_LIST_DIR}/../cmake/shared_source.cmake")

# The fake machine. FAKE_FOLDERS are the folders it holds, FAKE_LOG is every git run and every stop.
function(df_fake_source_has out folder)
  get_property(folders GLOBAL PROPERTY FAKE_FOLDERS)
  set(found FALSE)
  if(folder IN_LIST folders)
    set(found TRUE)
  endif()
  set(${out} ${found} PARENT_SCOPE)
endfunction()

function(df_fake_source_git failed why folder)
  string(REPLACE ";" " " command "${ARGN}")
  set_property(GLOBAL APPEND PROPERTY FAKE_LOG "git ${command}")
  set(result 0)
  if(command MATCHES "^fetch .* ${FAKE_ABSENT}$")
    set(result 128)
  endif()
  set(${failed} ${result} PARENT_SCOPE)
  set(${why} "no such commit" PARENT_SCOPE)
endfunction()

function(df_fake_source_make folder)
  set_property(GLOBAL APPEND PROPERTY FAKE_FOLDERS "${folder}")
endfunction()

function(df_fake_source_remove folder)
  get_property(folders GLOBAL PROPERTY FAKE_FOLDERS)
  list(REMOVE_ITEM folders "${folder}")
  set_property(GLOBAL PROPERTY FAKE_FOLDERS "${folders}")
endfunction()

function(df_fake_source_rename result from to)
  df_fake_source_remove("${from}")
  df_fake_source_make("${to}")
  set(${result} 0 PARENT_SCOPE)
endfunction()

function(df_fake_source_stop message)
  set_property(GLOBAL APPEND PROPERTY FAKE_LOG "stop ${message}")
endfunction()

function(df_shared_source_test)
  set(url "https://sources.invalid/lib.git")
  set(pin 0123456789012345678901234567890123456789)
  set(absent 9999999999999999999999999999999999999999)
  set(FAKE_ABSENT ${absent})
  set(FETCHCONTENT_FULLY_DISCONNECTED OFF)

  # Resolves a source on an emptied log and checks what was found, what ran and what the machine then holds.
  function(df_fake_source_resolves text expected_found expected_log expected_folders)
    set_property(GLOBAL PROPERTY FAKE_LOG "")
    set(found "unset")
    df_shared_source(found df_fake_source lib ${ARGN})
    get_property(log GLOBAL PROPERTY FAKE_LOG)
    get_property(folders GLOBAL PROPERTY FAKE_FOLDERS)
    if(NOT "${found}" STREQUAL "${expected_found}" OR NOT "${log}" STREQUAL "${expected_log}"
       OR NOT "${folders}" STREQUAL "${expected_folders}")
      message(FATAL_ERROR "shared source: ${text}: found '${found}', ran '${log}', holds '${folders}'")
    endif()
  endfunction()

  set_property(GLOBAL PROPERTY FAKE_FOLDERS "")
  set(ENV{FETCHCONTENT_BASE_DIR} "")
  df_fake_source_resolves("no folder is named" "" "" "" GIT_REPOSITORY "${url}" GIT_TAG "${pin}")

  set(ENV{FETCHCONTENT_BASE_DIR} "/nowhere/shared")
  df_fake_source_resolves("a tag can move" "" "" "" GIT_REPOSITORY "${url}" GIT_TAG v1.0)
  df_fake_source_resolves("a short commit is no pin" "" "" "" GIT_REPOSITORY "${url}" GIT_TAG 0123abc)
  df_fake_source_resolves("a repository on this machine" "" "" "" GIT_REPOSITORY "/origin" GIT_TAG "${pin}")
  set(FETCHCONTENT_FULLY_DISCONNECTED ON)
  df_fake_source_resolves("a build without a network fetches nothing" "" "" "" GIT_REPOSITORY "${url}" GIT_TAG "${pin}")
  set(FETCHCONTENT_FULLY_DISCONNECTED OFF)

  set(source "/nowhere/shared/lib-${pin}")
  string(CONCAT fetched "git init --quiet;git fetch --quiet --depth 1 ${url} ${pin};"
                        "git -c advice.detachedHead=false checkout --quiet FETCH_HEAD")
  df_fake_source_resolves("the exact commit is fetched without its history" "${source}" "${fetched}" "${source}"
           GIT_REPOSITORY "${url}" GIT_TAG "${pin}")
  df_fake_source_resolves("a later configure reads it with no repository" "${source}" "" "${source}"
           GIT_REPOSITORY "https://gone.invalid/lib.git" GIT_TAG "${pin}")

  string(CONCAT stopped "git init --quiet;git fetch --quiet --depth 1 ${url} ${absent};"
                        "stop source lib: could not fetch ${absent} of ${url}: no such commit")
  df_fake_source_resolves("a commit nobody has stops the configure and leaves nothing behind" "" "${stopped}" "${source}"
           GIT_REPOSITORY "${url}" GIT_TAG "${absent}")
endfunction()

# The environment belongs to the whole configure, so it is put back.
set(_df_shared_sources "$ENV{FETCHCONTENT_BASE_DIR}")
df_shared_source_test()
set(ENV{FETCHCONTENT_BASE_DIR} "${_df_shared_sources}")
