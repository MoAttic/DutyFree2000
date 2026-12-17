# SPDX-License-Identifier: GPL-3.0-or-later
# Monotonic Debian and package version rule:
#   - Override (-DDF_PACKAGE_VERSION=<version>) wins when set.
#   - Tagged commit (HEAD at v<version>): <version>.
#   - Untagged commit on full checkout: <base>+<count>.g<sha7>, where <count> rises with every commit.
#   - Debian version replaces the semver prerelease hyphen with "~" so prereleases sort before finals.
# Script mode:
#   cmake -DSOURCE=<repo> -DVERSION=<base> [-DOVERRIDE=<ver>] [-DDF_REQUIRE_GIT_VERSION=ON] \
#         -DOUT=<file> -P cmake/package_version.cmake

function(df_package_version out base source_dir override)
  if(override)
    set(${out} "${override}" PARENT_SCOPE)
    return()
  endif()
  execute_process(COMMAND git -C "${source_dir}" rev-parse --is-shallow-repository
    OUTPUT_VARIABLE shallow OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE status ERROR_VARIABLE detail)
  if(NOT status EQUAL 0)
    if(DF_REQUIRE_GIT_VERSION)
      message(FATAL_ERROR "package version: ${source_dir} is not a git checkout (${detail}). "
        "Build from a checkout or pass -DDF_PACKAGE_VERSION=<version>.")
    endif()
    set(${out} "${base}" PARENT_SCOPE)
    return()
  endif()
  if(shallow STREQUAL "true")
    if(DF_REQUIRE_GIT_VERSION)
      message(FATAL_ERROR "package version: ${source_dir} is a shallow clone, so the commit count is unknown. "
        "Run git fetch --unshallow --tags or pass -DDF_PACKAGE_VERSION=<version>.")
    endif()
    set(${out} "${base}" PARENT_SCOPE)
    return()
  endif()
  execute_process(COMMAND git -C "${source_dir}" describe --tags --long --abbrev=7 --match "v[0-9]*" HEAD
    OUTPUT_VARIABLE described OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE tag_status ERROR_VARIABLE detail)
  if(tag_status EQUAL 0 AND described MATCHES "^v(.+)-([0-9]+)-g([0-9a-f]+)$")
    set(tag_version "${CMAKE_MATCH_1}")
    set(count "${CMAKE_MATCH_2}")
    set(sha "${CMAKE_MATCH_3}")
    if(count EQUAL 0)
      set(${out} "${tag_version}" PARENT_SCOPE)
    else()
      set(${out} "${base}+${count}.g${sha}" PARENT_SCOPE)
    endif()
    return()
  endif()
  execute_process(COMMAND git -C "${source_dir}" rev-list --count HEAD
    OUTPUT_VARIABLE count OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE count_status ERROR_VARIABLE detail)
  execute_process(COMMAND git -C "${source_dir}" rev-parse --short=7 HEAD
    OUTPUT_VARIABLE sha OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE sha_status ERROR_VARIABLE detail)
  if(NOT count_status EQUAL 0 OR NOT sha_status EQUAL 0)
    if(DF_REQUIRE_GIT_VERSION)
      message(FATAL_ERROR "package version: cannot determine commit count in ${source_dir} (${detail}).")
    endif()
    set(${out} "${base}" PARENT_SCOPE)
    return()
  endif()
  set(${out} "${base}+${count}.g${sha}" PARENT_SCOPE)
endfunction()

function(df_deb_version out version)
  if(version MATCHES "^([0-9]+[.][0-9]+[.][0-9]+)-(.+)$")
    set(version "${CMAKE_MATCH_1}~${CMAKE_MATCH_2}")
  endif()
  set(${out} "${version}" PARENT_SCOPE)
endfunction()

if(CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
  df_package_version(version "${VERSION}" "${SOURCE}" "${OVERRIDE}")
  df_deb_version(deb "${version}")
  file(WRITE "${OUT}" "version=${version}\ndeb=${deb}\n")
endif()
