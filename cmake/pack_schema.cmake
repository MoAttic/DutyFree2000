# SPDX-License-Identifier: GPL-3.0-or-later
# The schema of an extracted pack, from packaging/install-manifest.json. The game, the installers and
# the Android package all read it here. Raise it there when a release changes what extract writes.
include_guard(GLOBAL)
set(DF_INSTALL_MANIFEST "${CMAKE_CURRENT_LIST_DIR}/../packaging/install-manifest.json")
file(READ "${DF_INSTALL_MANIFEST}" _df_install_manifest)
string(JSON DF_PACK_SCHEMA_VERSION GET "${_df_install_manifest}" pack_schema_version)

# Gives a target the schema its sources write into a pack.
function(df_pack_schema target)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${DF_INSTALL_MANIFEST}")
  target_compile_definitions(${target} PRIVATE DF_PACK_SCHEMA_VERSION=${DF_PACK_SCHEMA_VERSION})
endfunction()
