# SPDX-License-Identifier: GPL-3.0-or-later
# Build native installers for Windows, Linux and Android.
# Usage:
#   cmake -DDF_ROOT=<repo> -DDF_PLATFORM=<windows|linux|android> -DDF_OUTPUT=<path> \
#         -DDF_VERSION=<ver> [-DDF_CODE=<num>] -P packaging/build.cmake

cmake_minimum_required(VERSION 3.20)

if(NOT DEFINED DF_ROOT)
  get_filename_component(DF_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
endif()
if(NOT DEFINED DF_PLATFORM OR NOT DEFINED DF_OUTPUT OR NOT DF_VERSION)
  message(FATAL_ERROR "Set DF_PLATFORM, DF_OUTPUT and DF_VERSION")
endif()

include("${DF_ROOT}/cmake/package.cmake")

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

df_write_versions_inc("${DF_ROOT}/data/versions.json" "${work_dir}/versions.inc")
df_write_byte_array("${DF_ROOT}/packaging/README.txt" kReadmeBytes readme_decl)
df_write_byte_array("${DF_ROOT}/LICENSE" kLicenseBytes license_decl)
file(WRITE "${work_dir}/assets.inc" "${readme_decl}${license_decl}")

function(df_installer_codecs cc)
  foreach(codec IN ITEMS LzmaDec puff)
    df_run("${cc}" -O2 -fPIC -c "${DF_ROOT}/packaging/native/codecs/${codec}.c"
      -o "${work_dir}/${codec}.o")
  endforeach()
  set(codec_objects "${work_dir}/LzmaDec.o" "${work_dir}/puff.o" PARENT_SCOPE)
endfunction()

set(shimmy_args -DDF_BUILD_INSTALLER=ON "-DDF_SHIMMY_DIR=${DF_SHIMMY_DIR}")
function(df_build_runtime jobs)
  set(targets dutyfree2000)
  if(NOT DF_PLATFORM STREQUAL "android")
    list(APPEND targets shimmy)
  endif()
  if(DF_PLATFORM STREQUAL "linux")
    list(APPEND targets shimmy_backend_x11 shimmy_pack_run)
  endif()
  df_run("${CMAKE_COMMAND}" --build "${work_dir}/runtime" --target ${targets} --parallel "${jobs}")
  file(READ "${work_dir}/runtime/shimmy-path.txt" path)
  set(shimmy "${path}" PARENT_SCOPE)
  if(NOT DF_PLATFORM STREQUAL "android")
    file(READ "${work_dir}/runtime/shimmy-lib.txt" lib)
    set(shimmy_lib "${lib}" PARENT_SCOPE)
  endif()
  if(DF_PLATFORM STREQUAL "linux")
    file(READ "${work_dir}/runtime/shimmy-x11-plugin.txt" x11_plugin)
    file(READ "${work_dir}/runtime/shimmy-pack-run.txt" pack_run)
    set(shimmy_x11_plugin "${x11_plugin}" PARENT_SCOPE)
    set(shimmy_pack_run "${pack_run}" PARENT_SCOPE)
  endif()
endfunction()

function(df_cross_runtime)
  # Run the table generator on the host. Keep host libc headers out of the target include path.
  find_path(json_dir nlohmann/json.hpp PATHS /usr/include REQUIRED)
  file(COPY "${json_dir}/nlohmann" DESTINATION "${work_dir}")
  if(DF_PLATFORM STREQUAL "android")
    find_path(simde_dir simde/x86/sse4.1.h PATHS /usr/include REQUIRED)
    file(COPY "${simde_dir}/simde" DESTINATION "${work_dir}")
  endif()
  set(jobs "${DF_JOBS}")
  if(NOT jobs)
    cmake_host_system_information(RESULT jobs QUERY NUMBER_OF_LOGICAL_CORES)
    if(NOT jobs OR jobs LESS 1)
      set(jobs 2)
    endif()
  endif()
  set(ccache_args "")
  find_program(df_ccache ccache)
  if(df_ccache)
    list(APPEND ccache_args "-DCMAKE_C_COMPILER_LAUNCHER=${df_ccache}" "-DCMAKE_CXX_COMPILER_LAUNCHER=${df_ccache}")
  endif()
  df_run(g++ -std=c++20 -DDF_CHECK_PROMOTED_MAIN "${DF_ROOT}/tools/df_check_promoted.cpp"
    -o "${work_dir}/promoter")
  df_run("${CMAKE_COMMAND}" -S "${DF_ROOT}" -B "${work_dir}/runtime" -G Ninja
    -DBUILD_TESTING=OFF ${shimmy_args} "-DDF_APP_VERSION=${DF_VERSION}" -DCMAKE_BUILD_TYPE=Release -DCMAKE_DISABLE_FIND_PACKAGE_PkgConfig=ON
    "-DDF_HEADERS=${work_dir}" "-DDF_PROMOTER=${work_dir}/promoter" ${ccache_args} ${ARGN})
  df_build_runtime("${jobs}")
  set(shimmy "${shimmy}" PARENT_SCOPE)
  if(NOT DF_PLATFORM STREQUAL "android")
    set(shimmy_lib "${shimmy_lib}" PARENT_SCOPE)
  endif()
endfunction()

function(df_title_art objcopy format)
  foreach(asset IN ITEMS installer game dutyfree2000_title)
    set(input "dutyfree2000-${asset}-icon")
    if(asset STREQUAL "dutyfree2000_title")
      set(input dutyfree2000-title)
    endif()
    configure_file("${DF_ROOT}/assets/${input}.png" "${work_dir}/${asset}.png" COPYONLY)
    df_run("${CMAKE_COMMAND}" -E chdir "${work_dir}"
      "${objcopy}" -I binary -O "${format}" -B i386:x86-64
      --rename-section .data=.rodata,alloc,load,readonly,data,contents "${asset}.png" "${asset}.o")
    list(APPEND icons "${work_dir}/${asset}.o")
  endforeach()
  set(icons "${icons}" PARENT_SCOPE)
endfunction()

function(df_pack_portable platform binary_path)
  if(NOT DEFINED DF_PORTABLE_OUTPUT OR "${DF_PORTABLE_OUTPUT}" STREQUAL "")
    return()
  endif()
  get_filename_component(abs_portable "${DF_PORTABLE_OUTPUT}" ABSOLUTE)
  get_filename_component(portable_dir "${abs_portable}" DIRECTORY)
  file(MAKE_DIRECTORY "${portable_dir}")
  set(bundle_name "DutyFree2000-${DF_VERSION}-${platform}-x86_64")
  set(stage_root "${work_dir}/portable-stage")
  set(stage "${stage_root}/${bundle_name}")
  file(REMOVE_RECURSE "${stage_root}")
  file(MAKE_DIRECTORY "${stage}")
  file(COPY "${binary_path}" DESTINATION "${stage}")
  configure_file("${DF_ROOT}/packaging/PORTABLE.txt" "${stage}/README.txt" COPYONLY)
  configure_file("${DF_ROOT}/LICENSE" "${stage}/LICENSE" COPYONLY)
  file(WRITE "${stage}/version.txt" "${DF_VERSION}\n")
  file(WRITE "${stage}/portable.txt"
    "Keep this file beside the executable to store settings.json and memcards in this folder.\n")
  if(platform STREQUAL "windows")
    df_run("${CMAKE_COMMAND}" -E chdir "${stage_root}"
      "${CMAKE_COMMAND}" -E tar cf "${abs_portable}" --format=zip "${bundle_name}")
  else()
    file(CHMOD "${stage}/dutyfree2000"
      PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
    if(DEFINED shimmy_x11_plugin AND EXISTS "${shimmy_x11_plugin}")
      file(COPY "${shimmy_x11_plugin}" DESTINATION "${stage}")
    endif()
    df_run("${CMAKE_COMMAND}" -E chdir "${stage_root}"
      "${CMAKE_COMMAND}" -E tar czf "${abs_portable}" "${bundle_name}")
  endif()
endfunction()

if(DF_PLATFORM STREQUAL "windows")
  df_title_art(x86_64-w64-mingw32-objcopy pe-x86-64)
  configure_file("${DF_ROOT}/assets/dutyfree2000-installer.ico" "${work_dir}/installer.ico" COPYONLY)
  configure_file("${DF_ROOT}/assets/dutyfree2000-game.ico" "${work_dir}/game.ico" COPYONLY)
  configure_file("${DF_ROOT}/packaging/windows/installer.manifest" "${work_dir}/installer.manifest" COPYONLY)
  configure_file("${DF_ROOT}/packaging/windows/installer.rc" "${work_dir}/installer.rc" COPYONLY)
  configure_file("${DF_ROOT}/packaging/windows/game.rc" "${work_dir}/game.rc" COPYONLY)
  df_run("${CMAKE_COMMAND}" -E chdir "${work_dir}"
    x86_64-w64-mingw32-windres installer.rc -O coff -o installer_res.o)
  df_run("${CMAKE_COMMAND}" -E chdir "${work_dir}"
    x86_64-w64-mingw32-windres game.rc -O coff -o game_res.o)
  df_run(x86_64-w64-mingw32-g++ -std=c++20 -O2 -static -s -mwindows -municode -D_WIN32_WINNT=0x0601
    "-I${work_dir}" "${DF_ROOT}/packaging/windows/uninstall.cpp" "${work_dir}/installer_res.o"
    -lcomctl32 -lshell32 -lole32 -luuid -ladvapi32 -o "${work_dir}/Uninstall.exe")
  # objcopy derives the shared linker symbol from the input filename.
  file(RENAME "${work_dir}/Uninstall.exe" "${work_dir}/uninstaller")
  df_run("${CMAKE_COMMAND}" -E chdir "${work_dir}"
    x86_64-w64-mingw32-objcopy -I binary -O pe-x86-64 -B i386:x86-64
    --rename-section .data=.uninst,alloc,load,readonly,data,contents uninstaller uninstall.o)
  df_cross_runtime(-DCMAKE_SYSTEM_NAME=Windows -DCMAKE_C_COMPILER=x86_64-w64-mingw32-gcc-posix
    -DCMAKE_CXX_COMPILER=x86_64-w64-mingw32-g++-posix "-DDF_WIN_GAME_RES=${work_dir}/game_res.o")
  df_pack_portable(windows "${work_dir}/runtime/dutyfree2000.exe")
  df_run("${CMAKE_COMMAND}" -E chdir "${work_dir}/runtime"
    x86_64-w64-mingw32-objcopy -I binary -O pe-x86-64 -B i386:x86-64
    --rename-section .data=.payload,alloc,load,readonly,data,contents dutyfree2000.exe payload.o)
  df_installer_codecs(x86_64-w64-mingw32-gcc)
  df_run(x86_64-w64-mingw32-gcc -O2 "-I${DF_ROOT}/code" -c "${DF_ROOT}/code/qcommon/com_sha256.c" -o "${work_dir}/hash.o")
  df_run(x86_64-w64-mingw32-g++ -std=c++20 -O2 -static -s -mwindows -municode -D_WIN32_WINNT=0x0601 -DDF_GUI_INSTALLER "-I${shimmy}/include" "${work_dir}/runtime/payload.o"
    "${work_dir}/uninstall.o" "-DDF_INSTALLER_VERSION=\"${DF_VERSION}\"" "-I${DF_ROOT}/code" "-I${work_dir}"
    ${installer_sources} "${work_dir}/hash.o" ${codec_objects}
    ${icons} "${work_dir}/installer_res.o" "${shimmy_lib}" -lgdi32 -lcomdlg32 -lcomctl32 -lshell32 -lole32 -luuid -ladvapi32 -o "${DF_OUTPUT}")
elseif(DF_PLATFORM STREQUAL "linux")
  df_title_art(objcopy elf64-x86-64)
  df_run(g++ -std=c++20 -O2 -static-libstdc++ -static-libgcc -s "-I${work_dir}"
    "${DF_ROOT}/packaging/linux/uninstall.cpp" -lX11 -o "${work_dir}/uninstaller")
  df_run("${CMAKE_COMMAND}" -E chdir "${work_dir}"
    objcopy -I binary -O elf64-x86-64 -B i386:x86-64
    --rename-section .data=.rodata,alloc,load,readonly,data,contents uninstaller uninstall.o)
  set(linux_jobs "${DF_JOBS}")
  if(NOT linux_jobs)
    cmake_host_system_information(RESULT linux_jobs QUERY NUMBER_OF_LOGICAL_CORES)
    if(NOT linux_jobs OR linux_jobs LESS 1)
      set(linux_jobs 2)
    endif()
  endif()
  set(linux_ccache_args "")
  find_program(df_ccache ccache)
  if(df_ccache)
    list(APPEND linux_ccache_args "-DCMAKE_C_COMPILER_LAUNCHER=${df_ccache}" "-DCMAKE_CXX_COMPILER_LAUNCHER=${df_ccache}")
  endif()
  # A fresh build excludes generated guest sources even when packaging from a developer tree.
  df_run("${CMAKE_COMMAND}" -S "${DF_ROOT}" -B "${work_dir}/runtime" -G Ninja
    -DBUILD_TESTING=OFF ${shimmy_args} "-DDF_APP_VERSION=${DF_VERSION}" -DCMAKE_BUILD_TYPE=Release -DDFS_REQUIRE_SDL=ON ${linux_ccache_args})
  df_build_runtime("${linux_jobs}")
  df_pack_portable(linux "${work_dir}/runtime/dutyfree2000")
  df_installer_codecs(gcc)
  df_run(gcc -O2 "-I${DF_ROOT}/code" -c "${DF_ROOT}/code/qcommon/com_sha256.c" -o "${work_dir}/hash.o")
  set(setup_bin "${work_dir}/dutyfree2000-setup")
  set(ft_libs "")
  execute_process(COMMAND pkg-config --libs freetype2 fontconfig
    RESULT_VARIABLE ft_rc OUTPUT_VARIABLE ft_out OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  if(ft_rc EQUAL 0 AND NOT "${ft_out}" STREQUAL "")
    separate_arguments(ft_libs NATIVE_COMMAND "${ft_out}")
  endif()
  df_run(g++ -std=c++20 -O2 -static-libstdc++ -static-libgcc -s -DDF_GUI_INSTALLER -DDF_SHIMMY_BUNDLE
    "-I${shimmy}/include" -Wl,-z,noexecstack ${icons}
    "${work_dir}/uninstall.o" "-DDF_INSTALLER_VERSION=\"${DF_VERSION}\"" "-I${DF_ROOT}/code" "-I${work_dir}"
    ${installer_sources} "${work_dir}/hash.o" ${codec_objects}
    "${shimmy_lib}" ${ft_libs} -lwayland-client -lwayland-cursor -lxkbcommon -ldl -pthread -o "${setup_bin}")
  df_run("${shimmy_pack_run}"
    --output "${DF_OUTPUT}"
    --installer "${setup_bin}"
    --plugin "${shimmy_x11_plugin}"
    --game-bin "${work_dir}/runtime/dutyfree2000"
    --id dutyfree2000
    --version "${DF_VERSION}")
  df_run("${DF_OUTPUT}" --check)
elseif(DF_PLATFORM STREQUAL "android")
  if(NOT DEFINED ENV{ANDROID_HOME} OR "$ENV{ANDROID_HOME}" STREQUAL "")
    message(FATAL_ERROR "Set ANDROID_HOME to the Android SDK")
  endif()
  if(NOT DEFINED ENV{KEYSTORE} OR "$ENV{KEYSTORE}" STREQUAL "")
    message(FATAL_ERROR "Set KEYSTORE to the Android signing key")
  endif()
  set(sdk "$ENV{ANDROID_HOME}")
  set(tools "${sdk}/build-tools/35.0.0")
  set(platform "${sdk}/platforms/android-35/android.jar")

  set(android_src "${DF_ROOT}/packaging/android")
  set(ndk "${sdk}/ndk/27.2.12479018")
  set(abi arm64-v8a)
  set(game_dir "${work_dir}/game")
  set(installer_dir "${work_dir}/installer")
  foreach(dir IN ITEMS "${game_dir}" "${installer_dir}")
    file(MAKE_DIRECTORY "${dir}/lib/${abi}" "${dir}/assets" "${dir}/res/drawable" "${dir}/classes")
    file(COPY "${DF_ROOT}/LICENSE" "${DF_ROOT}/packaging/README.txt" DESTINATION "${dir}/assets")
  endforeach()
  configure_file("${DF_ROOT}/assets/dutyfree2000-game-icon.png"
                 "${installer_dir}/assets/dutyfree2000-logo.png" COPYONLY)
  df_cross_runtime("-DCMAKE_TOOLCHAIN_FILE=${ndk}/build/cmake/android.toolchain.cmake"
    -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-26 -DANDROID_STL=c++_static
    "-DCMAKE_LIBRARY_OUTPUT_DIRECTORY=${game_dir}/lib/${abi}")

  file(GLOB clang "${ndk}/toolchains/llvm/prebuilt/*/bin/aarch64-linux-android26-clang")
  df_installer_codecs("${clang}")
  df_run("${clang}" -O2 -fPIC "-I${DF_ROOT}/code" -c "${DF_ROOT}/code/qcommon/com_sha256.c"
    -o "${work_dir}/hash.o")
  df_run("${clang}++" -std=c++20 -shared -fPIC -O2 -static-libstdc++
    -ffunction-sections -fdata-sections -fvisibility=hidden -Wl,--gc-sections -Wl,--no-undefined
    -Wl,-z,max-page-size=16384 "-I${DF_ROOT}/code" "-I${work_dir}" "-I${DF_ROOT}/tools"
    ${installer_sources} "${DF_ROOT}/tools/df_ui_extract.cpp" "${DF_ROOT}/tools/df_elf.cpp"
    "${work_dir}/hash.o" ${codec_objects} -lz -o "${installer_dir}/lib/${abi}/libdfinstaller.so")

  set(java "${shimmy}/android/java/io/shimmy/installer")
  foreach(mode IN ITEMS values values-night)
    configure_file("${shimmy}/android/res/${mode}/styles.xml"
                   "${installer_dir}/res/${mode}/styles.xml" COPYONLY)
  endforeach()
  df_run(javac --release 11 -d "${work_dir}/host" "${java}/ShimmyApkZipBuilder.java" "${android_src}/test/Assemble.java")
  function(df_android_apk kind manifest library output)
    set(dir "${work_dir}/${kind}")
    configure_file("${DF_ROOT}/assets/dutyfree2000-${kind}-icon.png" "${dir}/res/drawable/icon.png" COPYONLY)
    df_run("${tools}/aapt2" compile --dir "${dir}/res" -o "${dir}/res.zip")
    df_run("${tools}/aapt2" link -I "${platform}" --manifest "${manifest}"
      --version-name "${DF_VERSION}" --version-code "${DF_CODE}" -A "${dir}/assets"
      -o "${dir}/base.apk" "${dir}/res.zip")
    file(GLOB sources "${android_src}/${kind}/*.java" "${android_src}/common/*.java")
    if(kind STREQUAL "installer")
      file(GLOB helpers "${java}/*.java")
      list(APPEND sources ${helpers})
    elseif(kind STREQUAL "game")
      list(APPEND sources
        "${java}/ShimmyCrash.java"
        "${java}/ShimmyCrashReport.java"
        "${java}/ShimmyCrashStore.java"
        "${java}/ShimmyCrashReportActivity.java"
        "${java}/ShimmyUi.java")
    endif()
    df_run(javac --release 11 -classpath "${platform}" -d "${dir}/classes" ${sources})
    file(GLOB_RECURSE classes "${dir}/classes/*.class")
    df_run("${tools}/d8" --min-api 26 --lib "${platform}" --output "${dir}" ${classes})
    df_run("${CMAKE_COMMAND}" -E chdir "${dir}" java -cp "${work_dir}/host"
      org.dutyfree2000.installer.Assemble base.apk "${output}" classes.dex "lib/${abi}/${library}")
    df_run("${tools}/zipalign" -c -P 16 4 "${output}")
  endfunction()
  df_android_apk(game "${android_src}/game/AndroidManifest.xml" libdutyfree2000.so "${installer_dir}/assets/game-template.apk")
  df_android_apk(installer "${android_src}/AndroidManifest.xml" libdfinstaller.so "${work_dir}/aligned.apk")
  if(DEFINED DF_ANDROID_ALIGNED_OUT AND NOT "${DF_ANDROID_ALIGNED_OUT}" STREQUAL "")
    get_filename_component(aligned_dir "${DF_ANDROID_ALIGNED_OUT}" DIRECTORY)
    file(MAKE_DIRECTORY "${aligned_dir}")
    configure_file("${work_dir}/aligned.apk" "${DF_ANDROID_ALIGNED_OUT}" COPYONLY)
  endif()
  df_run("${tools}/apksigner" sign --ks "$ENV{KEYSTORE}" --ks-pass env:STORE_PASSWORD
    --v4-signing-enabled false --out "${DF_OUTPUT}" "${work_dir}/aligned.apk")
  df_run("${tools}/apksigner" verify --verbose "${DF_OUTPUT}")
else()
  message(FATAL_ERROR "Unknown DF_PLATFORM: ${DF_PLATFORM}")
endif()

file(REMOVE_RECURSE "${work_dir}")
