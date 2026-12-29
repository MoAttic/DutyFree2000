# SPDX-License-Identifier: GPL-3.0-or-later
# Cross build for 64-bit ARM Linux with Clang and lld. The headers and libraries are the arm64 packages of Debian, the
# linux-arm64 role of ci/requirements.txt, installed beside those of the host or unpacked in the folder
# DF_ARM64_SYSROOT names.
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(DF_ARM64_TRIPLE aarch64-linux-gnu)
set(DF_ARM64_SYSROOT "" CACHE PATH "Folder with the unpacked arm64 packages, empty for those of the host")
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES DF_ARM64_SYSROOT)
set(CMAKE_C_COMPILER clang)
set(CMAKE_CXX_COMPILER clang++)
set(CMAKE_C_COMPILER_TARGET ${DF_ARM64_TRIPLE})
set(CMAKE_CXX_COMPILER_TARGET ${DF_ARM64_TRIPLE})
set(CMAKE_LIBRARY_ARCHITECTURE ${DF_ARM64_TRIPLE})
set(CMAKE_SYSROOT "${DF_ARM64_SYSROOT}")
# The Cortex-A53 is the slowest processor this build runs on, and any later 64-bit ARM runs its code.
set(CMAKE_C_FLAGS_INIT "-mcpu=cortex-a53")
set(CMAKE_CXX_FLAGS_INIT "-mcpu=cortex-a53")
foreach(kind EXE SHARED MODULE)
  set(CMAKE_${kind}_LINKER_FLAGS_INIT "-fuse-ld=lld")
endforeach()
# Programs come from the host. Headers and libraries come from the sysroot when there is one.
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
if(DF_ARM64_SYSROOT)
  set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
  set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
  set(ENV{PKG_CONFIG_SYSROOT_DIR} "${DF_ARM64_SYSROOT}")
endif()
# pkg-config of the host answers for the arm64 packages alone.
set(ENV{PKG_CONFIG_LIBDIR}
  "${DF_ARM64_SYSROOT}/usr/lib/${DF_ARM64_TRIPLE}/pkgconfig:${DF_ARM64_SYSROOT}/usr/share/pkgconfig")
