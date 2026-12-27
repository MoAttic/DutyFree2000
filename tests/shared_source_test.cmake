# SPDX-License-Identifier: GPL-3.0-or-later
# The sources df_shared_source leaves to FetchContent. No case runs a program or writes a file. Run with cmake -P.
include("${CMAKE_CURRENT_LIST_DIR}/../cmake/shared_source.cmake")

# Stands in for every program the function could start, so a case that gets that far fails.
function(execute_process)
  message(FATAL_ERROR "shared source: a source that is left alone started a program: ${ARGN}")
endfunction()

set(url "https://sources.invalid/lib.git")
set(pin 0123456789012345678901234567890123456789)

function(left_alone text)
  set(found "unset")
  df_shared_source(found lib ${ARGN})
  if(NOT "${found}" STREQUAL "")
    message(FATAL_ERROR "shared source: ${text}: found '${found}'")
  endif()
endfunction()

set(ENV{SHARED_SOURCES} "")
left_alone("no folder is named" GIT_REPOSITORY "${url}" GIT_TAG "${pin}")

set(ENV{SHARED_SOURCES} "/nowhere/shared")
left_alone("a tag can move" GIT_REPOSITORY "${url}" GIT_TAG v1.0)
left_alone("a short commit is no pin" GIT_REPOSITORY "${url}" GIT_TAG 0123abc)
left_alone("a repository on this machine" GIT_REPOSITORY "/origin" GIT_TAG "${pin}")
set(FETCHCONTENT_FULLY_DISCONNECTED ON)
left_alone("a build without a network fetches nothing" GIT_REPOSITORY "${url}" GIT_TAG "${pin}")
message(STATUS "shared source: ok")
