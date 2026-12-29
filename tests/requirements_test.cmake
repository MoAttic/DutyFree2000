# SPDX-License-Identifier: GPL-3.0-or-later
# The reader of ci/requirements.txt on texts held here. It reads no file and starts no program. cmake/tests.cmake
# includes it, so a failing case stops the configure.
include("${CMAKE_CURRENT_LIST_DIR}/../ci/requirements.cmake")

function(df_requirements_test)
  set(good "# pins
build toolchain llvm=22
build apt cmake   # a comment
build apt ninja-build
build llvm clang
build llvm libclang-rt
build tool ninja
linux apt cmake
")

  function(df_requirements_answers text query expected)
    df_requirements(answer why "${text}" ${query} ${ARGN})
    if(NOT why STREQUAL "" OR NOT "${answer}" STREQUAL "${expected}")
      message(FATAL_ERROR "requirements: ${query} ${ARGN}: got '${answer}' '${why}', expected '${expected}'")
    endif()
  endfunction()

  # A refusal answers nothing, so ci/deps.sh has nothing to hand to apt-get.
  function(df_requirements_refuses text query message)
    df_requirements(answer why "${text}" ${query} ${ARGN})
    if(NOT "${answer}" STREQUAL "" OR NOT "${why}" STREQUAL "${message}\n")
      message(FATAL_ERROR "requirements: ${query} ${ARGN}: got '${answer}' '${why}', expected '${message}'")
    endif()
  endfunction()

  df_requirements_answers("${good}" apt "cmake;ninja-build" build linux)
  # A package of another processor carries its name.
  df_requirements_answers("arm apt libc6-dev:arm64\n" apt "libc6-dev:arm64" arm)
  df_requirements_refuses("arm apt libc6-dev:\n" apt "ci/requirements.txt: line 1: bad package name libc6-dev:" arm)
  df_requirements_answers("${good}" llvm "clang-22;libclang-rt-22-dev" build)
  df_requirements_answers("${good}" tools "clang" build)
  df_requirements_answers("${good}" toolchain "22" llvm)

  # The bad line is the last one, after every package: each query still refuses the whole file and names the line.
  foreach(query IN ITEMS apt llvm tools)
    df_requirements_refuses("${good}build tool Bad_Name\n" ${query} "ci/requirements.txt: line 9: bad tool name Bad_Name" build)
  endforeach()
  df_requirements_refuses("${good}build tool Bad_Name\n" toolchain "ci/requirements.txt: line 9: bad tool name Bad_Name" llvm)
  df_requirements_refuses("${good}" apt "ci/deps.sh: unknown role windows" build windows)
endfunction()

df_requirements_test()
