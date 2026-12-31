# cmake/image.cmake - what a board packs: ZXF programs, initrd, SD card, boot partition.
#
# A program is built because a board's manifest lists it, not because of where its
# source lives:
#   boot.manifest          initrd packing list and the runtime spawn list
#   boot.serial.manifest   optional: UART shell, no display stack; smoke boots it
#   sd.manifest            programs on the SD card, in /bin
#   services.manifest      optional: services rootsvc starts from the SD card, in /sbin
#   startup                optional: zzsh script the boot manifest runs, on the SD card
# ZUZUOS_{BOOT,SD,SVC}_MANIFEST replace the board's (SVC NONE drops it).

set(ZUZUOS_IMAGE_DIR ${CMAKE_BINARY_DIR})

function(_zuzuos_manifest_progs out file)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${file})
  file(STRINGS ${file} _lines)
  set(_progs)
  foreach(_l IN LISTS _lines)
    string(STRIP "${_l}" _l)
    if(_l STREQUAL "" OR _l MATCHES "^#")
      continue()
    endif()
    string(REGEX REPLACE "\\|.*" "" _p "${_l}")
    string(STRIP "${_p}" _p)
    string(REGEX REPLACE "[ \t].*" "" _p "${_p}")
    get_filename_component(_p "${_p}" NAME)
    if(NOT TARGET ${_p})
      message(FATAL_ERROR "${file} lists ${_p}, but no zuzu_add_program() declares it")
    endif()
    list(APPEND _progs ${_p})
  endforeach()
  list(REMOVE_DUPLICATES _progs)
  set(${out} ${_progs} PARENT_SCOPE)
endfunction()

set(_bd ${ZUZUOS_BOARD_DIR})
if(ZUZUOS_BOOT_MANIFEST)
  set(_boot ${ZUZUOS_BOOT_MANIFEST})
  set(_serial "")
else()
  set(_boot ${_bd}/boot.manifest)
  set(_serial "")
  if(EXISTS ${_bd}/boot.serial.manifest)
    set(_serial ${_bd}/boot.serial.manifest)
  endif()
endif()
if(ZUZUOS_SD_MANIFEST)
  set(_sd ${ZUZUOS_SD_MANIFEST})
else()
  set(_sd ${_bd}/sd.manifest)
endif()
if(ZUZUOS_SVC_MANIFEST STREQUAL "NONE")
  set(_svc "")
elseif(ZUZUOS_SVC_MANIFEST)
  set(_svc ${ZUZUOS_SVC_MANIFEST})
elseif(EXISTS ${_bd}/services.manifest)
  set(_svc ${_bd}/services.manifest)
else()
  set(_svc "")
endif()

_zuzuos_manifest_progs(ZUZUOS_BOOT_PROGS ${_boot})
set(ZUZUOS_SERIAL_PROGS)
if(_serial)
  _zuzuos_manifest_progs(ZUZUOS_SERIAL_PROGS ${_serial})
endif()
set(ZUZUOS_SD_PROGS)
if(EXISTS ${_sd})
  _zuzuos_manifest_progs(ZUZUOS_SD_PROGS ${_sd})
endif()
if(CONFIG_CRASH_TOOL)
  list(APPEND ZUZUOS_SD_PROGS crash)
endif()
set(ZUZUOS_SVC_PROGS)
if(_svc)
  _zuzuos_manifest_progs(ZUZUOS_SVC_PROGS ${_svc})
endif()

set(_board_progs ${ZUZUOS_BOOT_PROGS} ${ZUZUOS_SERIAL_PROGS} ${ZUZUOS_SD_PROGS} ${ZUZUOS_SVC_PROGS})
list(REMOVE_DUPLICATES _board_progs)

get_property(_all_progs GLOBAL PROPERTY ZUZUOS_PROGRAMS)
foreach(_p IN LISTS _all_progs)
  set_target_properties(${_p} PROPERTIES EXCLUDE_FROM_ALL ON)
endforeach()

# ---- ZXF -----------------------------------------------------------------------------
set(_zxf_dir ${CMAKE_BINARY_DIR}/zxf)
foreach(_p IN LISTS _all_progs)
  add_custom_command(
    OUTPUT ${_zxf_dir}/${_p}.zxf
    COMMAND ${CMAKE_COMMAND} -E make_directory ${_zxf_dir}
    COMMAND ${CMAKE_OBJCOPY} --strip-debug $<TARGET_FILE:${_p}> ${_zxf_dir}/${_p}.stripped.elf
    COMMAND sh -c "'${Python3_EXECUTABLE}' '${ZUZU_SCRIPTS_DIR}/elf2zxf.py' \
'${_zxf_dir}/${_p}.stripped.elf' -o '${_zxf_dir}/${_p}.zxf' > /dev/null"
    DEPENDS ${_p} ${ZUZU_SCRIPTS_DIR}/elf2zxf.py
    COMMENT "ZXF ${_p}"
    VERBATIM)
endforeach()

set(_board_zxf)
foreach(_p IN LISTS _board_progs)
  list(APPEND _board_zxf ${_zxf_dir}/${_p}.zxf)
endforeach()
add_custom_target(programs ALL DEPENDS ${_board_zxf})

# ---- initrd --------------------------------------------------------------------------
# bin/<prog> for each boot program, the manifest as /boot.manifest, and anything
# hand-placed under initrdroot/ (absent by default: the initrd is RAM-resident).
find_program(ZUZUOS_CPIO cpio REQUIRED)
file(GLOB_RECURSE _initrd_root CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/initrdroot/*)

function(_zuzuos_initrd out manifest)
  set(_progs ${ARGN})
  set(_deps)
  foreach(_p IN LISTS _progs)
    list(APPEND _deps ${_zxf_dir}/${_p}.zxf)
  endforeach()
  string(REPLACE ";" "," _plist "${_progs}")
  add_custom_command(
    OUTPUT ${out}
    COMMAND ${CMAKE_COMMAND} -DOUT=${out} -DMANIFEST=${manifest} -DZXF_DIR=${_zxf_dir}
            -DPROGS=${_plist} -DROOT=${CMAKE_SOURCE_DIR}/initrdroot -DCPIO=${ZUZUOS_CPIO}
            -P ${CMAKE_SOURCE_DIR}/cmake/mkinitrd.cmake
    DEPENDS ${_deps} ${manifest} ${_initrd_root} ${CMAKE_SOURCE_DIR}/cmake/mkinitrd.cmake
    COMMENT "CPIO ${out}"
    VERBATIM)
endfunction()

set(ZUZUOS_INITRD ${ZUZUOS_IMAGE_DIR}/initrd.cpio)
_zuzuos_initrd(${ZUZUOS_INITRD} ${_boot} ${ZUZUOS_BOOT_PROGS})
set(_initrds ${ZUZUOS_INITRD})
if(_serial)
  set(ZUZUOS_INITRD_SERIAL ${ZUZUOS_IMAGE_DIR}/initrd-serial.cpio)
  _zuzuos_initrd(${ZUZUOS_INITRD_SERIAL} ${_serial} ${ZUZUOS_SERIAL_PROGS})
  list(APPEND _initrds ${ZUZUOS_INITRD_SERIAL})
else()
  set(ZUZUOS_INITRD_SERIAL ${ZUZUOS_INITRD})
endif()
add_custom_target(initrd ALL DEPENDS ${_initrds})

# ---- SD card -------------------------------------------------------------------------
# /bin and /sbin programs, /system/services.manifest, the board's startup script as
# /system/startup, sdroot/, and the zlibc sysroot (include/, lib/crt0.o, lib/lib*.a)
# for the on-device compiler. A program's ZUZUOS_SD_COPY property lists
# <dir>=<src> pairs: every file under <src> is copied into <dir>.
set(ZUZUOS_SD_IMG ${ZUZUOS_IMAGE_DIR}/sd.img)
set(ZUZUOS_SD_SIZE_MB 64 CACHE STRING "SD image size in MiB")
set(_sd_stage ${ZUZUOS_IMAGE_DIR}/sdcard)
set(_sd_libs zuzu c loop msg driver tty gfx log rnd time mbox block ztask net fs dev util)

set(_sd_inc ${ZUZU_INCLUDE_DIR})
set(_sd_archives)
foreach(_l IN LISTS _sd_libs)
  list(APPEND _sd_inc $<TARGET_PROPERTY:zuzu_${_l},INTERFACE_INCLUDE_DIRECTORIES>)
  list(APPEND _sd_archives $<TARGET_FILE:zuzu_${_l}>)
endforeach()
set(_sd_zxf)
set(_sd_copy)
foreach(_p IN LISTS ZUZUOS_SD_PROGS ZUZUOS_SVC_PROGS)
  list(APPEND _sd_zxf ${_zxf_dir}/${_p}.zxf)
  get_target_property(_c ${_p} ZUZUOS_SD_COPY)
  if(_c)
    list(APPEND _sd_copy ${_c})
  endif()
endforeach()
file(GLOB_RECURSE _sdroot CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/sdroot/*)
set(_boot_rc "")
if(EXISTS ${_bd}/startup)
  set(_boot_rc ${_bd}/startup)
endif()

file(GENERATE OUTPUT ${CMAKE_BINARY_DIR}/sdstage-vars.cmake CONTENT
"set(STAGE [[${_sd_stage}]])
set(ZXF_DIR [[${_zxf_dir}]])
set(SD_PROGS [[${ZUZUOS_SD_PROGS}]])
set(SVC_PROGS [[${ZUZUOS_SVC_PROGS}]])
set(SVC_MANIFEST [[${_svc}]])
set(BOOT_RC [[${_boot_rc}]])
set(SDROOT [[${CMAKE_SOURCE_DIR}/sdroot]])
set(SD_COPY [[${_sd_copy}]])
set(INCLUDE_DIRS [[${_sd_inc}]])
set(ARCHIVES [[${_sd_archives}]])
set(CRT0 [[$<TARGET_OBJECTS:zuzu_crt0>]])
")

set(_sd_lib_tgts)
foreach(_l IN LISTS _sd_libs)
  list(APPEND _sd_lib_tgts zuzu_${_l})
endforeach()

find_program(ZUZUOS_SH sh REQUIRED)
add_custom_command(
  OUTPUT ${ZUZUOS_SD_IMG}
  COMMAND ${CMAKE_COMMAND} -DVARS=${CMAKE_BINARY_DIR}/sdstage-vars.cmake
          -P ${CMAKE_SOURCE_DIR}/cmake/sdstage.cmake
  COMMAND ${ZUZUOS_SH} ${CMAKE_SOURCE_DIR}/scripts/mkfatimg.sh
          ${ZUZUOS_SD_IMG} ${_sd_stage} ${ZUZUOS_SD_SIZE_MB} ZUZU
  DEPENDS ${_sd_zxf} ${_svc} ${_boot_rc} ${_sdroot} ${_sd_lib_tgts} $<TARGET_OBJECTS:zuzu_crt0>
          ${CMAKE_BINARY_DIR}/sdstage-vars.cmake
          ${CMAKE_SOURCE_DIR}/cmake/sdstage.cmake ${CMAKE_SOURCE_DIR}/scripts/mkfatimg.sh
  COMMENT "IMG ${ZUZUOS_SD_IMG}"
  VERBATIM)
add_custom_target(sdimg DEPENDS ${ZUZUOS_SD_IMG})

# ---- boot partition --------------------------------------------------------------------
# Boards that boot from their own SD card (ZUZU_BOOT_FILES in the kernel SDK) get
# bootfs: the boot files, zuzu.img, the initrd and the dtb, plus the vendor firmware
# fetched into firmware/ by the rpi4-firmware target.
if(ZUZU_BOOT_FILES)
  set(ZUZUOS_BOOTFS ${ZUZUOS_IMAGE_DIR}/bootfs)
  set(_fw ${ZUZUOS_FIRMWARE_DIR})
  if(NOT _fw)
    set(_fw ${CMAKE_SOURCE_DIR}/firmware)
  endif()
  add_custom_target(bootfs
    COMMAND ${CMAKE_COMMAND} -E rm -rf ${ZUZUOS_BOOTFS}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${ZUZUOS_BOOTFS}
    COMMAND ${CMAKE_COMMAND} -E copy ${ZUZU_BOOT_FILES} ${ZUZU_KERNEL_IMG} ${ZUZUOS_INITRD}
            ${ZUZU_DTB} ${ZUZUOS_BOOTFS}
    COMMAND sh -c "if [ -d '${_fw}' ]; then cp -R '${_fw}/.' '${ZUZUOS_BOOTFS}/'; \
else echo 'bootfs: no firmware/; the card must already carry the vendor firmware (build the rpi4-firmware target)'; fi"
    COMMAND ${CMAKE_COMMAND} -E echo "bootfs: ${ZUZUOS_BOOTFS} ready; copy its contents onto the FAT32 boot partition"
    DEPENDS initrd
    COMMENT "Staging the boot partition in bootfs/"
    VERBATIM)
  add_custom_target(bootimg
    COMMAND ${ZUZUOS_SH} ${CMAKE_SOURCE_DIR}/scripts/mkfatimg.sh
            ${ZUZUOS_IMAGE_DIR}/boot.img ${ZUZUOS_BOOTFS} ${ZUZUOS_SD_SIZE_MB} ZUZU
    DEPENDS bootfs
    COMMENT "IMG ${ZUZUOS_IMAGE_DIR}/boot.img"
    VERBATIM)
else()
  foreach(_t bootfs bootimg)
    add_custom_target(${_t}
      COMMAND ${CMAKE_COMMAND} -E echo "${_t}: ${ZUZU_BOARD} boots via QEMU -kernel and has no boot partition"
      COMMAND ${CMAKE_COMMAND} -E false
      VERBATIM)
  endforeach()
endif()
