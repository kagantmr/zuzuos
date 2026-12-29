# cmake/superbuild.cmake - kernel SDK, then the userland against it.
#
#   <build>/kernel    the kernel build (ZUZU_SOURCE_DIR, the zuzu/ submodule by default)
#   <build>/sdk       the kernel SDK it installs
#   <build>/os        the userland: libraries, programs, initrd, SD image
#
# ZUZU_SOURCE_DIR may point at another kernel checkout, e.g. a sibling ../zuzu
# from CMakeUserPresets.json. The userland builds with ZUZUOS_CROSS, a toolchain
# that bundles newlib; ZUZU_KERNEL_CROSS, when set, replaces the kernel's
# default toolchain prefix.
#
# Another project can build on zuzuOS by including this file from its own
# top-level CMakeLists.txt (zuzuOS as a submodule): ZUZUOS_EXTRA_DIRS adds its
# program directories to the userland, ZUZUOS_BOARDS_DIR replaces boards/ with
# its own boards/<arch>/<board>/ manifests.
#
# Targets forwarded to the userland build: run, debug, smoke, sdimg, bootfs,
# bootimg, sysroot, sep-check, doc-check, doc-report, docs-site. kernel-menuconfig and
# menuconfig edit the kernel and zuzuOS configs. smoke-all smokes every preset.

include(ExternalProject)

get_filename_component(ZUZUOS_SOURCE_DIR ${CMAKE_CURRENT_LIST_DIR}/.. ABSOLUTE)
set(ZUZU_SOURCE_DIR ${ZUZUOS_SOURCE_DIR}/zuzu CACHE PATH "zuzu kernel source tree")
set(ZUZUOS_EXTRA_DIRS "" CACHE STRING "Extra program directories for the userland")
set(ZUZUOS_BOARDS_DIR ${ZUZUOS_SOURCE_DIR}/boards CACHE PATH "Directory of boards/<arch>/<board>/ manifests")
set(ZUZU_ARCH "" CACHE STRING "Target architecture")
set(ZUZU_BOARD "" CACHE STRING "Target board")
set(ZUZU_KERNEL_CROSS "" CACHE STRING "Kernel toolchain prefix; empty for the kernel's default")

if(NOT EXISTS ${ZUZU_SOURCE_DIR}/CMakeLists.txt)
  message(FATAL_ERROR "${ZUZU_SOURCE_DIR} has no CMakeLists.txt: git submodule update --init zuzu")
endif()
if(NOT ZUZU_ARCH OR NOT ZUZU_BOARD)
  message(FATAL_ERROR "ZUZU_ARCH and ZUZU_BOARD are unset; configure with a preset: cmake --list-presets")
endif()
if(NOT EXISTS ${ZUZU_SOURCE_DIR}/arch/${ZUZU_ARCH}/arch.cmake)
  message(FATAL_ERROR "the kernel has no arch/${ZUZU_ARCH}/")
endif()
include(${ZUZU_SOURCE_DIR}/arch/${ZUZU_ARCH}/arch.cmake)

# ---- userland toolchain --------------------------------------------------------------
# One compiler for both libc tiers: a <triple>-gcc that bundles newlib. Taken from
# PATH if its gcc carries libc.a, else from the usual Arm GNU Toolchain installs.
set(_triple ${ZUZU_ARCH_NEWLIB_TRIPLE})
if(NOT ZUZUOS_CROSS)
  set(_cross "")
  find_program(_plain_gcc ${_triple}-gcc NO_CACHE)
  if(_plain_gcc)
    execute_process(COMMAND ${_plain_gcc} -print-file-name=libc.a
      OUTPUT_VARIABLE _libc OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(IS_ABSOLUTE "${_libc}")
      set(_cross ${_triple}-)
    endif()
  endif()
  if(NOT _cross)
    file(GLOB _agt
      /Applications/ArmGNUToolchain/*/${_triple}/bin/${_triple}-gcc
      /usr/local/arm-gnu-toolchain*/bin/${_triple}-gcc
      /opt/arm-gnu-toolchain*/bin/${_triple}-gcc
      $ENV{HOME}/arm-gnu-toolchain*/bin/${_triple}-gcc)
    list(SORT _agt COMPARE NATURAL)
    if(_agt)
      list(GET _agt -1 _gcc)
      string(REGEX REPLACE "gcc$" "" _cross ${_gcc})
    endif()
  endif()
  if(NOT _cross)
    message(FATAL_ERROR "no ${_triple}-gcc with newlib found. Install the Arm GNU Toolchain "
      "or pass -DZUZUOS_CROSS=/path/to/${_triple}-")
  endif()
  set(ZUZUOS_CROSS ${_cross} CACHE STRING "Userland toolchain prefix (bundles newlib)")
endif()
message(STATUS "zuzuOS userland toolchain: ${ZUZUOS_CROSS}gcc")

# ---- kernel ------------------------------------------------------------------------------
set(ZUZUOS_KERNEL_BIN ${CMAKE_BINARY_DIR}/kernel)
set(ZUZUOS_SDK        ${CMAKE_BINARY_DIR}/sdk)
set(ZUZUOS_OS_BIN     ${CMAKE_BINARY_DIR}/os)

set(_kernel_args
  -DCMAKE_TOOLCHAIN_FILE=${ZUZU_SOURCE_DIR}/cmake/toolchain-${ZUZU_ARCH}.cmake
  -DZUZU_ARCH=${ZUZU_ARCH} -DZUZU_BOARD=${ZUZU_BOARD}
  -DCMAKE_INSTALL_PREFIX=${ZUZUOS_SDK}
  -DCMAKE_EXPORT_COMPILE_COMMANDS=${CMAKE_EXPORT_COMPILE_COMMANDS})
if(ZUZU_KERNEL_CROSS)
  list(APPEND _kernel_args -DZUZU_CROSS=${ZUZU_KERNEL_CROSS})
endif()

ExternalProject_Add(kernel
  SOURCE_DIR ${ZUZU_SOURCE_DIR}
  BINARY_DIR ${ZUZUOS_KERNEL_BIN}
  INSTALL_DIR ${ZUZUOS_SDK}
  CMAKE_ARGS ${_kernel_args}
  BUILD_ALWAYS ON
  USES_TERMINAL_CONFIGURE ON
  USES_TERMINAL_BUILD ON
  USES_TERMINAL_INSTALL ON)

# ---- userland -----------------------------------------------------------------------------
# Manifest overrides, for tests/run_qemu.sh and one-off images.
set(ZUZUOS_BOOT_MANIFEST "" CACHE FILEPATH "Boot manifest; empty for the board's")
set(ZUZUOS_SD_MANIFEST   "" CACHE FILEPATH "SD manifest; empty for the board's")
set(ZUZUOS_SVC_MANIFEST  "" CACHE STRING "SD services manifest; empty for the board's, NONE for none")
set(ZUZUOS_SMOKE_TIMEOUT 90 CACHE STRING "Seconds smoke waits for the system to come up")

string(REPLACE ";" "|" _extra "${ZUZUOS_EXTRA_DIRS}")
ExternalProject_Add(userland
  SOURCE_DIR ${ZUZUOS_SOURCE_DIR}
  LIST_SEPARATOR |
  BINARY_DIR ${ZUZUOS_OS_BIN}
  CMAKE_ARGS
    -DZUZUOS_USERLAND=ON
    -DCMAKE_TOOLCHAIN_FILE=${ZUZUOS_SDK}/lib/cmake/ZuzuKernel/toolchain-${ZUZU_ARCH}.cmake
    -DZUZU_CROSS=${ZUZUOS_CROSS}
    -DCMAKE_CXX_COMPILER=${ZUZUOS_CROSS}g++
    -DZuzuKernel_DIR=${ZUZUOS_SDK}/lib/cmake/ZuzuKernel
    -DZUZU_SOURCE_DIR=${ZUZU_SOURCE_DIR}
    -DZUZUOS_BOOT_MANIFEST=${ZUZUOS_BOOT_MANIFEST}
    -DZUZUOS_SD_MANIFEST=${ZUZUOS_SD_MANIFEST}
    -DZUZUOS_SVC_MANIFEST=${ZUZUOS_SVC_MANIFEST}
    -DZUZUOS_SMOKE_TIMEOUT=${ZUZUOS_SMOKE_TIMEOUT}
    -DZUZUOS_EXTRA_DIRS=${_extra}
    -DZUZUOS_BOARDS_DIR=${ZUZUOS_BOARDS_DIR}
    -DZUZUOS_FIRMWARE_DIR=${CMAKE_SOURCE_DIR}/firmware
    -DCMAKE_EXPORT_COMPILE_COMMANDS=${CMAKE_EXPORT_COMPILE_COMMANDS}
  INSTALL_COMMAND ""
  BUILD_ALWAYS ON
  DEPENDS kernel
  USES_TERMINAL_CONFIGURE ON
  USES_TERMINAL_BUILD ON)

foreach(_t run debug smoke sdimg bootfs bootimg sysroot sep-check doc-check doc-report docs-site menuconfig)
  add_custom_target(${_t}
    COMMAND ${CMAKE_COMMAND} --build ${ZUZUOS_OS_BIN} --target ${_t}
    DEPENDS userland
    USES_TERMINAL
    VERBATIM)
endforeach()

add_custom_target(kernel-menuconfig
  COMMAND ${CMAKE_COMMAND} --build ${ZUZUOS_KERNEL_BIN} --target menuconfig
  DEPENDS kernel-configure
  USES_TERMINAL
  VERBATIM)
ExternalProject_Add_StepTargets(kernel configure)

# rpi4 firmware is fetched into this tree's firmware/, never as part of a build.
if(ZUZU_BOARD STREQUAL "rpi4")
  set(_fw ${CMAKE_SOURCE_DIR}/firmware)
  set(_fw_base https://raw.githubusercontent.com/raspberrypi/firmware/master/boot)
  add_custom_target(rpi4-firmware
    COMMAND ${CMAKE_COMMAND} -E make_directory ${_fw}
    COMMAND curl -fsSL -o ${_fw}/start4.elf ${_fw_base}/start4.elf
    COMMAND curl -fsSL -o ${_fw}/fixup4.dat ${_fw_base}/fixup4.dat
    COMMENT "Fetching the Pi 4 firmware into firmware/"
    VERBATIM)
endif()

add_custom_target(smoke-all
  COMMAND ${CMAKE_COMMAND} -DSOURCE_DIR=${CMAKE_SOURCE_DIR} -P ${ZUZUOS_SOURCE_DIR}/cmake/smoke_all.cmake
  USES_TERMINAL
  VERBATIM)

# build/<preset>/initrd.cpio etc. and a top-level compile_commands.json, for
# humans and editors; they repoint at whichever preset built last.
add_custom_target(links ALL
  COMMAND ${CMAKE_COMMAND} -E create_symlink ${ZUZUOS_OS_BIN}/compile_commands.json
          ${CMAKE_SOURCE_DIR}/compile_commands.json
  DEPENDS userland
  VERBATIM)
