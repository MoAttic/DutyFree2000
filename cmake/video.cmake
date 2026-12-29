# SPDX-License-Identifier: GPL-3.0-or-later
# What draws the game on a desktop or a board. One build has one of them, and neither stands in for the other.
#   opengl     OpenGL 3.3 or OpenGL ES 3.0 on a GPU
#   software   the processor alone, for a board whose GPU is not used. SDL is built without OpenGL.
include_guard(GLOBAL)
set(DF_VIDEO "opengl" CACHE STRING "What draws the game: opengl or software")
set_property(CACHE DF_VIDEO PROPERTY STRINGS opengl software)
if(NOT DF_VIDEO MATCHES "^(opengl|software)$")
  message(FATAL_ERROR "DF_VIDEO is opengl or software, not '${DF_VIDEO}'")
endif()
if(ANDROID AND NOT DF_VIDEO STREQUAL "opengl")
  message(FATAL_ERROR "Android draws with OpenGL ES alone")
endif()
