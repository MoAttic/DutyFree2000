# SPDX-License-Identifier: GPL-3.0-or-later
# Writes guest_symbols.h, the one table with the guest addresses of every edition:
#   cmake -DGLOBALS=data/globals.tsv -DFUNCTIONS=data/promoted.tsv -DOUTPUT=guest_symbols.h -P guest_symbols.cmake
# The data symbols come from GLOBALS, with the guest functions that FUNCTIONS does not name. Both files
# have a column for each edition, in the same order. A name stands in one of the two files only. Rows
# named symbol[0], symbol[1] and so on make one array. CMake writes it, so a cross build needs no
# program of its own for it.
cmake_minimum_required(VERSION 3.24)
foreach(name IN ITEMS GLOBALS FUNCTIONS OUTPUT)
  if(NOT DEFINED ${name})
    message(FATAL_ERROR "guest_symbols.cmake needs -D${name}=<file>")
  endif()
endforeach()

set(value "(0x[0-9A-Fa-f]+|[0-9]+)")
set(editions "")
set(fields "")
set(seen "")
set(array "")
set(values_1 "")
set(values_2 "")
set(values_3 "")

# Ends the array that the last rows filled.
macro(close_array)
  if(NOT array STREQUAL "")
    string(APPEND fields "    uint32_t ${array}[${array_size}];\n")
    foreach(edition IN ITEMS 1 2 3)
      string(APPEND values_${edition} "        {${array_values_${edition}}},\n")
    endforeach()
    set(array "")
  endif()
endmacro()

# Starts a field or an array. Its name must be new.
macro(claim name)
  if("${name}" IN_LIST seen)
    message(FATAL_ERROR "${file}: ${name} has an address already")
  endif()
  list(APPEND seen "${name}")
endmacro()

foreach(file IN ITEMS "${GLOBALS}" "${FUNCTIONS}")
  file(STRINGS "${file}" rows REGEX "^[^#]")
  list(POP_FRONT rows header)
  if(NOT header MATCHES "^symbol\tunit\t([^\t]+)\t([^\t]+)\t([^\t]+)(\tstatus)?$")
    message(FATAL_ERROR "${file}: the header is not symbol, unit and three editions")
  endif()
  set(found "${CMAKE_MATCH_1};${CMAKE_MATCH_2};${CMAKE_MATCH_3}")
  if(editions STREQUAL "")
    set(editions "${found}")
  elseif(NOT editions STREQUAL found)
    message(FATAL_ERROR "${file}: the editions are ${found}, not ${editions}")
  endif()
  foreach(row IN LISTS rows)
    if(row MATCHES "^([A-Za-z_][A-Za-z0-9_]*)\t[^\t]+\t${value}\t${value}\t${value}(\t[a-z]+)?$")
      set(row_values "${CMAKE_MATCH_2};${CMAKE_MATCH_3};${CMAKE_MATCH_4}")
      set(name "${CMAKE_MATCH_1}")
      close_array()
      claim("${name}")
      string(APPEND fields "    uint32_t ${name};\n")
      foreach(edition IN ITEMS 1 2 3)
        list(POP_FRONT row_values address)
        string(APPEND values_${edition} "        ${address},\n")
      endforeach()
    elseif(row MATCHES "^([A-Za-z_][A-Za-z0-9_]*)\\[([0-9]+)\\]\t[^\t]+\t${value}\t${value}\t${value}$")
      set(row_values "${CMAKE_MATCH_3};${CMAKE_MATCH_4};${CMAKE_MATCH_5}")
      set(name "${CMAKE_MATCH_1}")
      set(index "${CMAKE_MATCH_2}")
      if(index EQUAL 0)
        close_array()
        claim("${name}")
        set(array "${name}")
        set(array_size 0)
        foreach(edition IN ITEMS 1 2 3)
          set(array_values_${edition} "")
        endforeach()
      endif()
      if(NOT name STREQUAL array OR NOT index EQUAL array_size)
        message(FATAL_ERROR "${file}: ${name}[${index}] does not follow the row before it")
      endif()
      math(EXPR array_size "${array_size} + 1")
      foreach(edition IN ITEMS 1 2 3)
        list(POP_FRONT row_values address)
        string(APPEND array_values_${edition} "${address}, ")
      endforeach()
    else()
      message(FATAL_ERROR "${file}: not a name, a unit and three values: ${row}")
    endif()
  endforeach()
  close_array()
endforeach()

list(TRANSFORM editions REPLACE "(.+)" "\"\\1\"" OUTPUT_VARIABLE quoted)
list(JOIN quoted ", " quoted)
file(CONFIGURE OUTPUT "${OUTPUT}" @ONLY CONTENT [[
// Written by cmake/guest_symbols.cmake.
#pragma once
#include <cstdint>
#include <string_view>

/** The guest addresses of one edition. A symbol that the edition lacks is zero. */
struct GuestSymbols {
@fields@};

/** The editions, in the order of their addresses. */
inline constexpr std::string_view kGuestEditions[] = {@quoted@};

/** The guest addresses of each edition. */
inline constexpr GuestSymbols kGuestSymbols[] = {
    {
@values_1@    },
    {
@values_2@    },
    {
@values_3@    },
};
]])
