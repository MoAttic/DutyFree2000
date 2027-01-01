# SPDX-License-Identifier: GPL-3.0-or-later
# The disc extractor and the edition tables it compiles against. df_tool and the standalone game link it,
# so it is defined whether or not TS_GEN is set.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS data/versions.json)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/data/versions.json" editions)
string(JSON count LENGTH "${editions}" versions)
math(EXPR last "${count} - 1")
set(rows "")
set(version_rows "")
foreach(i RANGE 0 ${last})
  string(JSON key MEMBER "${editions}" versions ${i})
  string(JSON digest GET "${editions}" versions "${key}" sha256)
  string(JSON boot GET "${editions}" versions "${key}" disc_id)
  string(JSON name GET "${editions}" versions "${key}" name)
  string(JSON elf_size GET "${editions}" versions "${key}" elf_size)
  string(JSON entry GET "${editions}" versions "${key}")
  string(JSON entry SET "${entry}" version "\"${key}\"")
  string(APPEND rows "{\"${key}\", \"${digest}\", \"${boot}\"},\n")
  string(REPLACE "\\" "\\\\" q_name "${name}")
  string(REPLACE "\"" "\\\"" q_name "${q_name}")
  string(REPLACE "\\" "\\\\" q_meta "${entry}")
  string(REPLACE "\"" "\\\"" q_meta "${q_meta}")
  string(REPLACE "\n" "\\n" q_meta "${q_meta}")
  string(REPLACE "\r" "\\r" q_meta "${q_meta}")
  string(APPEND version_rows "{\"${key}\", \"${boot}\", ${elf_size}, \"${digest}\", \"${q_meta}\\n\", \"${q_name}\"},\n")
endforeach()
file(CONFIGURE OUTPUT editions.inc CONTENT "@rows@")
file(CONFIGURE OUTPUT versions.inc CONTENT "@version_rows@")

# Where each edition keeps the text of its languages, for ui/strings.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS data/ui_symbols.tsv)
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/data/ui_symbols.tsv" language_rows
  REGEX "\tdata\t(english|french|italian|german|spanish)\t")
set(table_rows "")
foreach(row IN LISTS language_rows)
  string(REPLACE "\t" ";" field "${row}")
  list(GET field 0 key)
  list(GET field 2 language)
  list(GET field 3 address)
  list(GET field 4 size)
  string(APPEND table_rows "{\"${key}\", \"${language}\", ${address}, ${size}},\n")
endforeach()
file(CONFIGURE OUTPUT language_tables.inc CONTENT "@table_rows@")

add_library(df_standalone_extractor STATIC packaging/native/install.cpp
  packaging/native/ui_strings.cpp)
target_include_directories(df_standalone_extractor PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" code packaging/native)
target_link_libraries(df_standalone_extractor PRIVATE df_chd_codecs df_level dfs_qcommon df_elf df_host
  nlohmann_json::nlohmann_json)
