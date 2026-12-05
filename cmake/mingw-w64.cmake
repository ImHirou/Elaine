# SPDX-License-Identifier: GPL-3.0-or-later
# A Windows build made on Linux (the windows-cross preset): MinGW-w64's GCC and, for what the server
# links, MSYS2's packages as tools/cross/sysroot.py unpacks them. It proves that the Windows side
# compiles and links; what it makes is run on Windows (docs/conventions/platforms.md).
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)

get_filename_component(mc_root ${CMAKE_CURRENT_LIST_DIR}/.. ABSOLUTE)
# The distribution's compiler, or one unpacked under .cache/cross/toolchain (no root needed).
find_program(MC_MINGW_CXX x86_64-w64-mingw32-g++ HINTS ${mc_root}/.cache/cross/toolchain/usr/bin REQUIRED)
get_filename_component(mc_mingw_bin ${MC_MINGW_CXX} DIRECTORY)
set(CMAKE_CXX_COMPILER ${MC_MINGW_CXX})
set(CMAKE_RC_COMPILER ${mc_mingw_bin}/x86_64-w64-mingw32-windres)

set(MC_SYSROOT ${mc_root}/.cache/cross/sysroot/ucrt64 CACHE PATH "Where tools/cross/sysroot.py unpacked MSYS2's packages")
if(NOT IS_DIRECTORY ${MC_SYSROOT}/lib/pkgconfig)
  message(FATAL_ERROR "${MC_SYSROOT} is not there: run tools/cross/sysroot.py")
endif()
set(CMAKE_FIND_ROOT_PATH ${MC_SYSROOT})
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
# The packages' .pc files say prefix=/ucrt64: --define-prefix makes it where the file is found.
set(ENV{PKG_CONFIG_LIBDIR} ${MC_SYSROOT}/lib/pkgconfig)
set(ENV{PKG_CONFIG_PATH} "")
set(PKG_CONFIG_ARGN --define-prefix)
