# SPDX-License-Identifier: GPL-3.0-or-later
function(df_embed target source name section)
  add_custom_command(OUTPUT "${name}.o"
    COMMAND "${CMAKE_COMMAND}" -E copy "${source}" "${name}"
    COMMAND "${CMAKE_OBJCOPY}" -I binary -O "${format}" -B "${bfd_arch}"
      --rename-section ".data=${section},alloc,load,readonly,data,contents" "${name}" "${name}.o"
    DEPENDS "${source}" VERBATIM)
  target_sources(${target} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/${name}.o")
endfunction()

function(df_embed_icons target assets)
  df_embed(${target} "${assets}/dutyfree2000-title.png" dutyfree2000_title.png .rodata)
  foreach(icon installer game)
    df_embed(${target} "${assets}/dutyfree2000-${icon}-icon.png" "${icon}.png" .rodata)
  endforeach()
endfunction()
