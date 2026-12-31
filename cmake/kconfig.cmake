# cmake/kconfig.cmake - zuzuOS's own Kconfig, at configure time.
#
# The build directory keeps a .config seeded from the Kconfig defaults; the
# menuconfig target edits it and the next build re-runs configure. The kernel's
# scripts/kconf.py does the work. User code never sees the kernel's autoconf.h:
# it is built with -include zuzuos/config.h, which carries LOG_LEVEL from this
# config and ZUZU_BENCH from the kernel SDK, since BENCH changes the syscall
# numbering and must match the kernel it runs on.
#
# Sets ZUZUOS_OPT_LEVEL, ZUZUOS_DEBUG, ZUZUOS_LOG_LEVEL and ZUZUOS_CONFIG_H.

set(_cfg ${CMAKE_BINARY_DIR}/.config)
set(_out ${CMAKE_BINARY_DIR}/kconfig)
set(_kconf ${Python3_EXECUTABLE} ${ZUZU_SOURCE_DIR}/scripts/kconf.py --kconfig Kconfig --config ${_cfg})
if(NOT EXISTS ${ZUZU_SOURCE_DIR}/scripts/kconf.py)
  message(FATAL_ERROR "ZUZU_SOURCE_DIR (${ZUZU_SOURCE_DIR}) has no scripts/kconf.py")
endif()

if(NOT EXISTS ${_cfg})
  execute_process(COMMAND ${_kconf} olddefconfig
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR} COMMAND_ERROR_IS_FATAL ANY)
endif()
execute_process(COMMAND ${_kconf} sync --out ${_out}
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR} COMMAND_ERROR_IS_FATAL ANY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_cfg} ${CMAKE_SOURCE_DIR}/Kconfig)

include(${_out}/config.cmake)
set(ZUZUOS_OPT_LEVEL ${CONFIG_OPT_LEVEL})
set(ZUZUOS_DEBUG ${CONFIG_DEBUG})
set(ZUZUOS_LOG_LEVEL ${CONFIG_LOG_LEVEL})

set(ZUZUOS_CONFIG_H ${CMAKE_BINARY_DIR}/include/zuzuos/config.h)
set(_h "/* Generated from the zuzuOS config and the kernel SDK; do not edit. */\n")
if(ZUZU_CONFIG_ZUZU_BENCH)
  string(APPEND _h "#define CONFIG_ZUZU_BENCH 1\n")
endif()
string(APPEND _h "#define CONFIG_LOG_LEVEL ${ZUZUOS_LOG_LEVEL}\n")
if(CONFIG_CRASH_TOOL)
  string(APPEND _h "#define CONFIG_CRASH_TOOL 1\n")
endif()
file(CONFIGURE OUTPUT ${ZUZUOS_CONFIG_H} CONTENT "${_h}" @ONLY)

foreach(_cmd menuconfig olddefconfig)
  add_custom_target(${_cmd}
    COMMAND ${_kconf} ${_cmd} --out ${_out}
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    USES_TERMINAL
    VERBATIM)
endforeach()
