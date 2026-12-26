# SPDX-License-Identifier: GPL-3.0-or-later
# Build native installers for Windows, Linux and Android.
# Usage:
#   cmake -DDF_ROOT=<repo> -DDF_PLATFORM=<windows|linux|android> -DDF_OUTPUT=<path> \
#         -DDF_VERSION=<ver> [-DDF_CODE=<num>] -P packaging/build.cmake
#
# windows and linux also build the Portable archive when DF_PORTABLE_DIR names the folder for it.
# DF_FILE_VERSION is the version its file name carries, DF_VERSION when not set. The archive holds
# the clean game binary, portable.txt, README.txt and LICENSE, in Shimmy's Portable naming. Its LICENSE
# file ends with the third party notices, since the archive has these four files and no other.
#
# Every build tree below shares the dependency sources in DF_DEPS_DIR, inside the work folder when not
# set. A tree is pruned as soon as no later step reads its objects.

cmake_minimum_required(VERSION 3.20)

if(NOT DEFINED DF_ROOT)
  get_filename_component(DF_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
endif()
if(NOT DEFINED DF_PLATFORM OR NOT DEFINED DF_OUTPUT OR NOT DF_VERSION)
  message(FATAL_ERROR "Set DF_PLATFORM, DF_OUTPUT and DF_VERSION")
endif()

include("${DF_ROOT}/cmake/pack_schema.cmake")

function(df_json_escape input out_var)
  string(REPLACE "\\" "\\\\" s "${input}")
  string(REPLACE "\"" "\\\"" s "${s}")
  string(REPLACE "\n" "\\n" s "${s}")
  string(REPLACE "\r" "\\r" s "${s}")
  set(${out_var} "\"${s}\"" PARENT_SCOPE)
endfunction()

function(df_write_versions_inc json_path out_path)
  file(READ "${json_path}" raw)
  string(JSON count LENGTH "${raw}" versions)
  math(EXPR last "${count} - 1")
  set(lines "")
  foreach(i RANGE 0 ${last})
    string(JSON key MEMBER "${raw}" versions ${i})
    string(JSON name GET "${raw}" versions "${key}" name)
    df_json_escape("${name}" q_name)
    string(JSON disc_id GET "${raw}" versions "${key}" disc_id)
    string(JSON elf_size GET "${raw}" versions "${key}" elf_size)
    string(JSON sha256 GET "${raw}" versions "${key}" sha256)
    string(JSON entry GET "${raw}" versions "${key}")
    string(JSON entry SET "${entry}" version "\"${key}\"")
    df_json_escape("${key}" q_key)
    df_json_escape("${disc_id}" q_disc)
    df_json_escape("${sha256}" q_sha)
    df_json_escape("${entry}\n" q_meta)
    string(APPEND lines "{${q_key}, ${q_disc}, ${elf_size}, ${q_sha}, ${q_meta}, ${q_name}},\n")
  endforeach()
  file(WRITE "${out_path}" "${lines}")
endfunction()

function(df_write_byte_array file_path symbol out_var)
  file(READ "${file_path}" hex HEX)
  string(REGEX REPLACE "(..)" "0x\\1, " bytes "${hex}")
  set(${out_var} "constexpr unsigned char ${symbol}[] = { ${bytes} };\n" PARENT_SCOPE)
endfunction()

function(df_run)
  execute_process(COMMAND ${ARGN} RESULT_VARIABLE rc)
  if(NOT rc EQUAL 0)
    message(FATAL_ERROR "Command failed (${rc}): ${ARGN}")
  endif()
endfunction()

# Removes everything a finished build tree holds but the one file a later step reads.
function(df_prune_tree tree keep)
  if(NOT EXISTS "${tree}/${keep}")
    message(FATAL_ERROR "The build left no ${keep} in ${tree}")
  endif()
  file(GLOB entries "${tree}/*")
  list(REMOVE_ITEM entries "${tree}/${keep}")
  file(REMOVE_RECURSE ${entries})
endfunction()

# The Portable archive beside the installer: the runtime build's clean game binary, portable.txt,
# README.txt and LICENSE. Shimmy names and packs it.
function(df_package_portable game_binary)
  include("${shimmy}/cmake/ShimmyPortableArchive.cmake")
  get_filename_component(OUTPUT_DIR "${DF_PORTABLE_DIR}" ABSOLUTE)
  set(PRODUCT DutyFree2000)
  set(TITLE DutyFree2000)
  set(VERSION "${DF_VERSION}")
  if(DF_FILE_VERSION)
    set(VERSION "${DF_FILE_VERSION}")
  endif()
  set(PLATFORM "${DF_PLATFORM}")
  set(ARCH "${df_arch}")
  set(BINARY "${game_binary}")
  file(READ "${DF_ROOT}/LICENSE" license)
  file(READ "${DF_ROOT}/packaging/THIRD_PARTY.txt" notices)
  file(MAKE_DIRECTORY "${work_dir}/portable")
  file(WRITE "${work_dir}/portable/LICENSE" "${license}\n${notices}")
  set(LICENSE "${work_dir}/portable/LICENSE")
  set(README "${DF_ROOT}/packaging/PORTABLE.txt")
  set(NAME_CASE lower)
  shimmy_portable_archive_build()
endfunction()

get_filename_component(abs_out "${DF_OUTPUT}" ABSOLUTE)
get_filename_component(out_dir "${abs_out}" DIRECTORY)
file(MAKE_DIRECTORY "${out_dir}")
if(DEFINED DF_WORK_DIR AND NOT "${DF_WORK_DIR}" STREQUAL "")
  get_filename_component(work_dir "${DF_WORK_DIR}" ABSOLUTE)
  file(REMOVE_RECURSE "${work_dir}")
else()
  string(RANDOM LENGTH 8 tmp_suffix)
  set(work_dir "${out_dir}/df-pkg-${DF_PLATFORM}-${tmp_suffix}")
endif()
file(MAKE_DIRECTORY "${work_dir}")
if(DEFINED DF_DEPS_DIR AND NOT "${DF_DEPS_DIR}" STREQUAL "")
  get_filename_component(deps_dir "${DF_DEPS_DIR}" ABSOLUTE)
else()
  set(deps_dir "${work_dir}/deps")
endif()

df_write_versions_inc("${DF_ROOT}/data/versions.json" "${work_dir}/versions.inc")
df_write_byte_array("${DF_ROOT}/packaging/README.txt" kReadmeBytes readme_decl)
df_write_byte_array("${DF_ROOT}/LICENSE" kLicenseBytes license_decl)
df_write_byte_array("${DF_ROOT}/packaging/THIRD_PARTY.txt" kNoticeBytes notice_decl)
file(WRITE "${work_dir}/assets.inc" "${readme_decl}${license_decl}${notice_decl}")

set(jobs "${DF_JOBS}")
if(NOT jobs)
  set(jobs 1)
endif()
set(common -G Ninja -DBUILD_TESTING=OFF -DCMAKE_BUILD_TYPE=Release
  "-DDF_APP_VERSION=${DF_VERSION}" "-DDF_WORK_DIR=${work_dir}" "-DMOTECH_SOURCE_DIR=${DF_MOTECH_DIR}"
  "-DFETCHCONTENT_BASE_DIR=${deps_dir}")
# A launcher the environment names reaches every configure below by itself.
find_program(df_ccache ccache)
if(df_ccache AND NOT DEFINED ENV{CMAKE_C_COMPILER_LAUNCHER})
  list(APPEND common "-DCMAKE_C_COMPILER_LAUNCHER=${df_ccache}" "-DCMAKE_CXX_COMPILER_LAUNCHER=${df_ccache}")
endif()
# Local copies of what the build otherwise fetches, for a build without a network.
foreach(name IN ITEMS JOLTPHYSICS=DF_JOLT_DIR OZZ=DF_OZZ_DIR)
  string(REPLACE "=" ";" name "${name}")
  list(GET name 0 library)
  list(GET name 1 from)
  if(${from})
    list(APPEND common "-DFETCHCONTENT_SOURCE_DIR_${library}=${${from}}")
  endif()
endforeach()
set(df_arch "x86_64")
if(DEFINED DF_ARCH AND NOT "${DF_ARCH}" STREQUAL "")
  set(df_arch "${DF_ARCH}")
endif()
set(targets dutyfree2000)
if(DF_PLATFORM STREQUAL "windows")
  if(df_arch STREQUAL "x86" OR df_arch STREQUAL "i686" OR df_arch STREQUAL "i386")
    set(df_arch "x86")
    list(APPEND common -DCMAKE_SYSTEM_NAME=Windows -DCMAKE_SYSTEM_PROCESSOR=i686
      -DCMAKE_C_COMPILER=i686-w64-mingw32-gcc-posix -DCMAKE_CXX_COMPILER=i686-w64-mingw32-g++-posix)
    # SSE2 is the 32 bit baseline, so vector values pass in registers and floats round as on the
    # 64 bit builds. Windows enters callbacks on a 4 byte stack, which each frame realigns.
    set(x86_flags "-msse2 -mfpmath=sse -mstackrealign")
    list(APPEND common "-DCMAKE_C_FLAGS=${x86_flags}" "-DCMAKE_CXX_FLAGS=${x86_flags}")
  else()
    list(APPEND common -DCMAKE_SYSTEM_NAME=Windows -DCMAKE_C_COMPILER=x86_64-w64-mingw32-gcc-posix
      -DCMAKE_CXX_COMPILER=x86_64-w64-mingw32-g++-posix)
  endif()
elseif(DF_PLATFORM STREQUAL "linux")
  if(df_arch STREQUAL "x86" OR df_arch STREQUAL "i686" OR df_arch STREQUAL "i386")
    set(df_arch "x86")
    list(APPEND common "-DCMAKE_C_FLAGS=-m32" "-DCMAKE_CXX_FLAGS=-m32")
  endif()
elseif(DF_PLATFORM STREQUAL "android")
  if(NOT DEFINED ENV{ANDROID_HOME} OR "$ENV{ANDROID_HOME}" STREQUAL "")
    message(FATAL_ERROR "Set ANDROID_HOME to the Android SDK")
  endif()
  set(ndk "$ENV{ANDROID_HOME}/ndk/29.0.14206865")
  if(NOT EXISTS "${ndk}/build/cmake/android.toolchain.cmake")
    message(FATAL_ERROR "Android NDK r29 (29.0.14206865) is missing under ${ndk}")
  endif()
  list(APPEND common "-DCMAKE_TOOLCHAIN_FILE=${ndk}/build/cmake/android.toolchain.cmake"
    -DANDROID_PLATFORM=android-26 -DANDROID_STL=c++_static)
  list(APPEND targets dfinstaller)
else()
  message(FATAL_ERROR "Unknown DF_PLATFORM: ${DF_PLATFORM}")
endif()

# The Android ABIs and the 32 bit Windows build take the vector intrinsics from simde.
if(DF_PLATFORM STREQUAL "android" OR (DF_PLATFORM STREQUAL "windows" AND df_arch STREQUAL "x86"))
  find_path(simde_dir simde/x86/sse4.1.h PATHS /usr/include REQUIRED)
  file(COPY "${simde_dir}/simde" DESTINATION "${work_dir}")
endif()

if(NOT DF_PLATFORM STREQUAL "linux")
  find_path(json_dir nlohmann/json.hpp PATHS /usr/include REQUIRED)
  file(COPY "${json_dir}/nlohmann" DESTINATION "${work_dir}")
  df_run("${CMAKE_COMMAND}" -S "${DF_ROOT}" -B "${work_dir}/host" -G Ninja -DDF_BUILD_PROMOTER=ON
    "-DMOTECH_SOURCE_DIR=${DF_MOTECH_DIR}" "-DFETCHCONTENT_BASE_DIR=${deps_dir}")
  df_run("${CMAKE_COMMAND}" --build "${work_dir}/host" --target df_check_promoted --parallel "${jobs}")
  list(APPEND common -DCMAKE_DISABLE_FIND_PACKAGE_PkgConfig=ON "-DDF_HEADERS=${work_dir}"
    "-DDF_PROMOTER=${work_dir}/host/df_check_promoted")
endif()

if(DF_PLATFORM STREQUAL "android")
  # One universal APK carrying 64-bit and 32-bit ARM and x86 ABIs.
  set(android_abis arm64-v8a armeabi-v7a x86_64 x86)
  set(game_libs "")
  set(extractor_libs "")
  foreach(abi IN LISTS android_abis)
    df_run("${CMAKE_COMMAND}" -S "${DF_ROOT}" -B "${work_dir}/runtime-${abi}" ${common} "-DANDROID_ABI=${abi}"
      "-DCMAKE_LIBRARY_OUTPUT_DIRECTORY=${work_dir}/native/${abi}"
      "-DDF_SHIMMY_DIR=${DF_SHIMMY_DIR}" "-DDF_SDL3_DIR=${DF_SDL3_DIR}")
    df_run("${CMAKE_COMMAND}" --build "${work_dir}/runtime-${abi}" --target ${targets} --parallel "${jobs}")
    list(APPEND game_libs "${abi}=${work_dir}/native/${abi}/libdutyfree2000.so")
    list(APPEND extractor_libs "${abi}=${work_dir}/native/${abi}/libdfinstaller.so")
    # The libraries are in native/, so the tree has nothing left to give.
    file(READ "${work_dir}/runtime-${abi}/shimmy-path.txt" shimmy)
    file(REMOVE_RECURSE "${work_dir}/runtime-${abi}")
  endforeach()
else()
  df_run("${CMAKE_COMMAND}" -S "${DF_ROOT}" -B "${work_dir}/runtime" ${common}
    "-DDF_SHIMMY_DIR=${DF_SHIMMY_DIR}" "-DDF_SDL3_DIR=${DF_SDL3_DIR}")
  df_run("${CMAKE_COMMAND}" --build "${work_dir}/runtime" --target ${targets} --parallel "${jobs}")
  file(READ "${work_dir}/runtime/shimmy-path.txt" shimmy)
  # The installer and the Portable archive read the game binary alone.
  if(DF_PLATFORM STREQUAL "windows")
    set(game_binary "dutyfree2000.exe")
  else()
    set(game_binary "dutyfree2000")
  endif()
  df_prune_tree("${work_dir}/runtime" "${game_binary}")
endif()
# The promoter served the runtime configure and build only.
file(REMOVE_RECURSE "${work_dir}/host")

if(DF_PLATFORM STREQUAL "android")
  if(NOT DEFINED DF_CODE)
    set(DF_CODE 1)
  endif()
  include("${shimmy}/cmake/ShimmyAndroidApk.cmake")
  if(DF_ANDROID_TEST_KEY)
    set(signing TEST_KEY)
  elseif(DEFINED ENV{KEYSTORE} AND NOT "$ENV{KEYSTORE}" STREQUAL "")
    set(signing KEYSTORE "$ENV{KEYSTORE}" KEYSTORE_PASSWORD_ENV STORE_PASSWORD)
  else()
    message(FATAL_ERROR "Set KEYSTORE to the Android signing key")
  endif()
  shimmy_android_apk(
    WORK_DIR "${work_dir}/apk" OUTPUT "${abs_out}" ${signing}
    VERSION_NAME "${DF_VERSION}" VERSION_CODE "${DF_CODE}"
    GAME_ID dutyfree2000 TITLE DutyFree2000
    PACKAGE_ID org.dutyfree2000
    MEDIA_LABEL "TimeSplitters disc image" MEDIA_EXTENSIONS iso bin chd
    LOGO_PNG "${DF_ROOT}/assets/dutyfree2000-title.png"
    ICON_PNG "${DF_ROOT}/assets/dutyfree2000-game-icon.png"
    EXTRACTOR_LIBRARY dfinstaller EXTRACTOR_NATIVE_LIBS ${extractor_libs}
    GAME_ACTIVITY NATIVE GAME_NATIVE_LIBRARY dutyfree2000
    GAME_NATIVE_LIBS ${game_libs}
    DATA_DIR edition DATA_MARKER_FILE disc.bin PACK_SCHEMA_VERSION "${DF_PACK_SCHEMA_VERSION}"
    GAME_ASSETS "LICENSE=${DF_ROOT}/LICENSE" "README.txt=${DF_ROOT}/packaging/README.txt"
      "THIRD_PARTY.txt=${DF_ROOT}/packaging/THIRD_PARTY.txt")
else()
  df_run("${CMAKE_COMMAND}" -S "${DF_ROOT}" -B "${work_dir}/setup" ${common}
    -DDF_BUILD_INSTALLER=ON "-DDF_SHIMMY_DIR=${shimmy}" "-DDF_OUTPUT=${abs_out}")
  df_run("${CMAKE_COMMAND}" --build "${work_dir}/setup" --target bundle --parallel "${jobs}")
  if(DF_PLATFORM STREQUAL "linux")
    df_run("${abs_out}" --check)
  endif()
  # The installer is written, so its tree goes before the Portable archive is packed.
  file(REMOVE_RECURSE "${work_dir}/setup")
  if(DF_PORTABLE_DIR)
    df_package_portable("${work_dir}/runtime/${game_binary}")
  endif()
endif()
file(REMOVE_RECURSE "${work_dir}")
