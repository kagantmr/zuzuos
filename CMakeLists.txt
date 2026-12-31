# zuzuOS - userland and images on top of the zuzu kernel.
#
#   cmake --preset arm-vexpress-a15
#   cmake --build --preset arm-vexpress-a15                      kernel, programs, initrd
#   cmake --build --preset arm-vexpress-a15 --target smoke       boot and check it came up
#
# This file is two projects. Configured from a preset it is the superbuild
# (cmake/superbuild.cmake): it builds the kernel from ZUZU_SOURCE_DIR, installs
# its SDK, then builds the userland as a second project from this same
# directory, which sees the kernel only through that SDK.

cmake_minimum_required(VERSION 3.31)

if(NOT ZUZUOS_USERLAND)
  project(zuzuOS-superbuild NONE)
  include(cmake/superbuild.cmake)
  return()
endif()

project(zuzuOS VERSION 0.1.0 LANGUAGES C CXX ASM)

find_package(Python3 REQUIRED COMPONENTS Interpreter)
find_package(ZuzuKernel REQUIRED)

if(NOT ZUZUOS_BOARDS_DIR)
  set(ZUZUOS_BOARDS_DIR ${CMAKE_SOURCE_DIR}/boards)
endif()
set(ZUZUOS_BOARD_DIR ${ZUZUOS_BOARDS_DIR}/${ZUZU_ARCH}/${ZUZU_BOARD})
if(NOT IS_DIRECTORY ${ZUZUOS_BOARD_DIR})
  message(FATAL_ERROR "no ${ZUZU_ARCH}/${ZUZU_BOARD} in ${ZUZUOS_BOARDS_DIR}")
endif()
include(${ZUZUOS_BOARD_DIR}/board.cmake OPTIONAL)

include(cmake/kconfig.cmake)

set(ZUZUOS_USER_LD ${CMAKE_SOURCE_DIR}/lib/libzuzu/user.ld)
set(ZUZUOS_INCLUDES_zlibc ${CMAKE_SOURCE_DIR}/lib/libc/include ${CMAKE_SOURCE_DIR}/lib/libzuzu/include)
set(ZUZUOS_INCLUDES_newlib ${CMAKE_SOURCE_DIR}/lib/libzuzu/include ${CMAKE_SOURCE_DIR}/lib/libposix/include)
set(ZUZUOS_PROGRAM_DIR ${CMAKE_BINARY_DIR}/bin)
include(cmake/sysroot.cmake)
include(cmake/ZuzuProgram.cmake)

add_subdirectory(lib)
# A directory under a group is a program if it has a CMakeLists.txt, otherwise a
# category (drivers/net, services/log, ...) whose subdirectories are the programs.
foreach(_group drivers services shell gui utils apps tests)
  file(GLOB _dirs LIST_DIRECTORIES true ${CMAKE_SOURCE_DIR}/${_group}/*)
  foreach(_d IN LISTS _dirs)
    if(EXISTS ${_d}/CMakeLists.txt)
      add_subdirectory(${_d})
    elseif(IS_DIRECTORY ${_d})
      file(GLOB _progs LIST_DIRECTORIES true ${_d}/*)
      foreach(_p IN LISTS _progs)
        if(EXISTS ${_p}/CMakeLists.txt)
          add_subdirectory(${_p})
        endif()
      endforeach()
    endif()
  endforeach()
endforeach()
foreach(_d IN LISTS ZUZUOS_EXTRA_DIRS)
  string(MAKE_C_IDENTIFIER ${_d} _bin)
  add_subdirectory(${_d} ${CMAKE_BINARY_DIR}/extra/${_bin})
endforeach()

include(cmake/image.cmake)
include(cmake/run.cmake)
include(cmake/checks.cmake)

_zuzuos_sysroot()
