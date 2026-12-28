# SPDX-License-Identifier: GPL-3.0-or-later
# Puts the pictures of assets/ui into the game as df_menu_pictures.inc. The cursors are cursor1.png and
# cursor2.png, each with a _hover picture beside it. A style without its pictures cannot be chosen.
function(df_menu_pictures target)
  file(GLOB pictures CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/assets/ui/*.png")
  set(arrays "")
  set(rows "")
  foreach(picture IN LISTS pictures)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${picture}")
    get_filename_component(name "${picture}" NAME)
    get_filename_component(symbol "${picture}" NAME_WE)
    file(READ "${picture}" bytes HEX)
    string(REGEX REPLACE "(..)" "0x\\1," bytes "${bytes}")
    string(APPEND arrays "constexpr unsigned char k_${symbol}[] = {${bytes}};\n")
    string(APPEND rows "    Picture{\"${name}\", k_${symbol}},\n")
  endforeach()
  list(LENGTH pictures count)
  set(folder "${CMAKE_CURRENT_BINARY_DIR}/menu_pictures")
  file(CONFIGURE OUTPUT "${folder}/df_menu_pictures.inc" CONTENT "// Written by cmake/menu_pictures.cmake.
#include <array>
#include <cstdint>
#include <span>
#include <string_view>
namespace {
/** A picture inside the program. */
struct Picture {
    std::string_view name;
    std::span<const uint8_t> bytes;
};
@arrays@/** Every picture of assets/ui. */
constexpr std::array<Picture, @count@> kMenuPictures = {
@rows@};
} // namespace
" @ONLY)
  target_include_directories(${target} PRIVATE "${folder}")
endfunction()
