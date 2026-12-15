# SPDX-License-Identifier: GPL-3.0-or-later
# Native installer sources for packaging/build.cmake in script mode.
if(CMAKE_SCRIPT_MODE_FILE)
  set(installer_sources "${DF_ROOT}/packaging/${DF_PLATFORM}/setup.cpp")
  if(NOT DF_PLATFORM STREQUAL "android")
    list(APPEND installer_sources
      "${DF_ROOT}/packaging/native/install.cpp"
      "${DF_ROOT}/packaging/${DF_PLATFORM}/runtime.cpp")
  endif()
  return()
endif()

set(CPACK_GENERATOR "TGZ;DEB")
set(CPACK_PACKAGE_NAME "${dfs_package}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Native launcher for local DutyFree2000 builds")
set(CPACK_PACKAGE_VERSION "0.1.0" CACHE STRING "Linux launcher package version")
set(CPACK_PACKAGE_FILE_NAME "${dfs_package}-${CPACK_PACKAGE_VERSION}")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
set(CPACK_DEBIAN_PACKAGE_MAINTAINER "DutyFree2000")
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
include(CPack)
