# cmake/run.cmake - booting zuzuOS under QEMU.
#
#   run     boot on the serial console (Ctrl-A X quits)
#   debug   boot stopped, gdb on tcp::1234 (kernel symbols: the SDK's boot/zuzu.elf)
#   smoke   boot headless and check it came up: zztest off the SD card where the
#           board sets ZUZUOS_SMOKE_FULL, else just the shell prompt. Boots the
#           board's boot.serial.manifest where it has one, since it reads the UART.
#
# run reads these from the environment:
#   NET=user|bridged|pcap   the board's user-mode NIC (default); vmnet-bridged on en0
#                           (QEMU under sudo); or user-mode with traffic in PCAP_FILE
#   GRAPHIC=1               QEMU's display window instead of -nographic; the serial
#                           console stays on the terminal. GFX_BACKEND picks it
#                           (cocoa on macOS, gtk elsewhere)
# Boards QEMU cannot emulate set ZUZU_SMOKE_NONE_REASON in the kernel SDK; their
# smoke only builds the images.

set(ZUZUOS_SMOKE_TIMEOUT 90 CACHE STRING "Seconds smoke waits for the system to come up")

set(_drive "")
if(ZUZU_QEMU_SD_DRIVE)
  string(REPLACE "@SD_IMG@" "${ZUZUOS_SD_IMG}" _drive "${ZUZU_QEMU_SD_DRIVE}")
endif()

function(_zuzuos_qemu_vars file initrd)
  string(REPLACE ";" " " _cpu_line "-M ${ZUZU_QEMU_MACHINE} -cpu ${ZUZU_QEMU_CPU} -m ${ZUZU_QEMU_MEM}")
  string(REPLACE ";" " " _net "${ZUZU_QEMU_NET}")
  string(REPLACE ";" " " _drv "${_drive}")
  file(WRITE ${file}.tmp
"QEMU_BIN='${ZUZU_QEMU_BIN}'
QEMU_MACHINE_ARGS='${_cpu_line}'
QEMU_DTB='${ZUZU_DTB}'
QEMU_INITRD='${initrd}'
QEMU_KERNEL='${ZUZU_KERNEL_IMG}'
QEMU_BOARD_NET='${_net}'
QEMU_NIC_MODEL='${ZUZU_QEMU_NIC_MODEL}'
QEMU_SD_DRIVE='${_drv}'
SMOKE_PY='${ZUZU_SCRIPTS_DIR}/smoke.py'
SMOKE_TIMEOUT='${ZUZUOS_SMOKE_TIMEOUT}'
SMOKE_FULL='${ZUZUOS_SMOKE_FULL}'
PYTHON='${Python3_EXECUTABLE}'
")
  file(COPY_FILE ${file}.tmp ${file} ONLY_IF_DIFFERENT)
  file(REMOVE ${file}.tmp)
endfunction()

_zuzuos_qemu_vars(${CMAKE_BINARY_DIR}/qemu.vars ${ZUZUOS_INITRD})
_zuzuos_qemu_vars(${CMAKE_BINARY_DIR}/qemu-serial.vars ${ZUZUOS_INITRD_SERIAL})

set(_qemu ${ZUZUOS_SH} ${CMAKE_SOURCE_DIR}/scripts/qemu.sh)
set(_sd_dep)
if(_drive)
  set(_sd_dep sdimg)
endif()

if(ZUZU_SMOKE_NONE_REASON)
  foreach(_t run debug)
    add_custom_target(${_t}
      COMMAND ${CMAKE_COMMAND} -E echo "${_t}: ${ZUZU_BOARD} cannot boot under QEMU: ${ZUZU_SMOKE_NONE_REASON}"
      COMMAND ${CMAKE_COMMAND} -E false
      VERBATIM)
  endforeach()
  set(_smoke_deps initrd programs)
  if(ZUZU_BOOT_FILES)
    list(APPEND _smoke_deps bootfs)
  endif()
  add_custom_target(smoke
    COMMAND ${CMAKE_COMMAND} -E echo "smoke: ${ZUZU_BOARD} build-only: ${ZUZU_SMOKE_NONE_REASON}"
    DEPENDS ${_smoke_deps}
    VERBATIM)
  return()
endif()

add_custom_target(run
  COMMAND ${_qemu} run ${CMAKE_BINARY_DIR}/qemu.vars
  DEPENDS initrd ${_sd_dep}
  USES_TERMINAL
  VERBATIM)

add_custom_target(debug
  COMMAND ${CMAKE_COMMAND} -E echo "debug: QEMU stopped, attach gdb to tcp::1234 with ${ZUZU_KERNEL_ELF}"
  COMMAND ${_qemu} debug ${CMAKE_BINARY_DIR}/qemu.vars
  DEPENDS initrd ${_sd_dep}
  USES_TERMINAL
  VERBATIM)

add_custom_target(smoke
  COMMAND ${_qemu} smoke ${CMAKE_BINARY_DIR}/qemu-serial.vars
  DEPENDS initrd ${_sd_dep}
  USES_TERMINAL
  VERBATIM)
