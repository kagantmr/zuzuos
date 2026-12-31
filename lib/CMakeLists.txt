# lib/ - the runtime (libzuzu, zlibc, libposix) and the zuzu libraries.
# A library is listed after the libraries in its DEPS.

file(GLOB _zuzu_src CONFIGURE_DEPENDS libzuzu/src/*.c)
zuzu_add_library(zuzu SOURCES ${_zuzu_src} INCLUDE libzuzu/include)

foreach(_libc zlibc newlib)
  if(_libc STREQUAL "newlib")
    set(_t zuzu_crt0_newlib)
    set(_alias zuzu::newlib::crt0)
  else()
    set(_t zuzu_crt0)
    set(_alias zuzu::crt0)
  endif()
  add_library(${_t} OBJECT libzuzu/src/arch/${ZUZU_ARCH}/crt0.S)
  add_library(${_alias} ALIAS ${_t})
  _zuzu_libc_flags(${_t} ${_libc})
  if(_libc STREQUAL "newlib")
    target_compile_definitions(${_t} PRIVATE ZUZU_NEWLIB)
  endif()
endforeach()

file(GLOB_RECURSE _dev_src CONFIGURE_DEPENDS libdev/src/*.c)
zuzu_add_library(dev SOURCES ${_dev_src} INCLUDE libdev/include)

file(GLOB _loop_src CONFIGURE_DEPENDS libloop/src/*.c)
zuzu_add_library(loop SOURCES ${_loop_src} INCLUDE libloop/include)

file(GLOB _msg_src CONFIGURE_DEPENDS libmsg/src/*.c)
zuzu_add_library(msg SOURCES ${_msg_src} INCLUDE libmsg/include libproto/include DEPS loop)

file(GLOB _tty_src CONFIGURE_DEPENDS libtty/src/*.c)
zuzu_add_library(tty SOURCES ${_tty_src} INCLUDE libtty/include DEPS msg)

file(GLOB_RECURSE _ztask_src CONFIGURE_DEPENDS libztask/src/*.c)
zuzu_add_library(ztask SOURCES ${_ztask_src} INCLUDE libztask/include)

file(GLOB _c_src CONFIGURE_DEPENDS libc/src/*.c)
zuzu_add_library(c LIBC zlibc SOURCES ${_c_src} ${ZUZU_COMMON_SOURCES} INCLUDE libc/include DEPS tty ztask)
zuzu_add_library(cxx LIBC zlibc SOURCES libcxx/src/cxxrt.cpp DEPS c)

file(GLOB _log_src CONFIGURE_DEPENDS liblog/src/*.c)
zuzu_add_library(log SOURCES ${_log_src} INCLUDE liblog/include DEPS msg)

file(GLOB _rnd_src CONFIGURE_DEPENDS librnd/src/*.c)
zuzu_add_library(rnd SOURCES ${_rnd_src} INCLUDE librnd/include DEPS msg)

file(GLOB _time_src CONFIGURE_DEPENDS libtime/src/*.c)
zuzu_add_library(time SOURCES ${_time_src} INCLUDE libtime/include DEPS msg)

file(GLOB _mbox_src CONFIGURE_DEPENDS libmbox/src/*.c)
zuzu_add_library(mbox SOURCES ${_mbox_src} INCLUDE libmbox/include DEPS msg)

file(GLOB _block_src CONFIGURE_DEPENDS libblock/src/*.c)
zuzu_add_library(block SOURCES ${_block_src} INCLUDE libblock/include DEPS msg)

file(GLOB _driver_src CONFIGURE_DEPENDS libdriver/src/*.c)
zuzu_add_library(driver SOURCES ${_driver_src} INCLUDE libdriver/include DEPS msg)

file(GLOB_RECURSE _util_src CONFIGURE_DEPENDS libutil/src/*.c)
zuzu_add_library(util SOURCES ${_util_src} INCLUDE libutil/include DEPS dev log
  NEWLIB_EXCLUDE libutil/src/spawn.c)

file(GLOB_RECURSE _fs_src CONFIGURE_DEPENDS libfs/src/*.c)
zuzu_add_library(fs SOURCES ${_fs_src} INCLUDE libfs/include DEPS msg)

file(GLOB _litter_src CONFIGURE_DEPENDS liblitter/src/*.c)
zuzu_add_library(litter SOURCES ${_litter_src} INCLUDE liblitter/include DEPS fs)

file(GLOB_RECURSE _net_src CONFIGURE_DEPENDS libnet/src/*.c)
zuzu_add_library(net SOURCES ${_net_src} INCLUDE libnet/include DEPS msg)

file(GLOB _gfx_src CONFIGURE_DEPENDS libgfx/src/*.c)
zuzu_add_library(gfx SOURCES ${_gfx_src} INCLUDE libgfx/include DEPS msg)

file(GLOB _zgfx_src CONFIGURE_DEPENDS libzgfx/src/*.c)
zuzu_add_library(zgfx SOURCES ${_zgfx_src} INCLUDE libzgfx/include DEPS dev fs gfx)

file(GLOB _posix_src CONFIGURE_DEPENDS libposix/src/*.c)
zuzu_add_library(posix LIBC newlib SOURCES ${_posix_src} INCLUDE libposix/include DEPS fs time tty util)

zuzu_add_library(cxxrt LIBC newlib SOURCES libcxxrt/src/guards.cpp libcxxrt/src/locks.cpp
  libcxxrt/src/unwind.cpp INCLUDE libcxxrt/include DEPS ztask)
zuzu_add_library(cxxthread LIBC newlib SOURCES libcxxrt/src/threads.cpp libcxxrt/src/fs_dir.cpp
  DEPS cxxrt posix)

zuzu_add_library(monocypher NOINSTALL
  SOURCES ${CMAKE_SOURCE_DIR}/vendor/monocypher/monocypher.c
  INCLUDE ${CMAKE_SOURCE_DIR}/vendor/monocypher)

# LVGL builds only for a program that links it
set(_lvgl ${CMAKE_SOURCE_DIR}/vendor/lvgl)
if(EXISTS ${_lvgl}/src)
  file(GLOB_RECURSE _lvgl_src ${_lvgl}/src/*.c)
  list(FILTER _lvgl_src EXCLUDE REGEX "^${_lvgl}/src/(drivers|libs)/")
  file(GLOB _lvgl_glue CONFIGURE_DEPENDS liblvgl/src/*.c)
  zuzu_add_library(lvgl LIBC zlibc NOINSTALL DEPS fs time util ztask zgfx
    SOURCES ${_lvgl_src} ${_lvgl_glue}
    INCLUDE liblvgl/include ${_lvgl})
  set_target_properties(zuzu_lvgl PROPERTIES EXCLUDE_FROM_ALL ON)
  target_include_directories(zuzu_lvgl PRIVATE ${_lvgl}/src/osal)
  target_compile_options(zuzu_lvgl PRIVATE -w)
  target_compile_definitions(zuzu_lvgl PRIVATE LV_CONF_PATH="lv_conf.h")

  # Pictures. Uses LVGL's PNG and JPEG decoders but none of its other code.
  file(GLOB _img_src CONFIGURE_DEPENDS libimg/src/*.c)
  zuzu_add_library(img LIBC zlibc NOINSTALL DEPS fs zgfx
    SOURCES ${_img_src} INCLUDE libimg/include)
  target_include_directories(zuzu_img PRIVATE liblvgl/include libztask/include ${_lvgl})
  set_source_files_properties(libimg/src/jpeg.c libimg/src/png.c PROPERTIES COMPILE_OPTIONS -w)
endif()

# TLS client. Mbed TLS builds only for a program that links tls.
include(${CMAKE_SOURCE_DIR}/cmake/mbedtls.cmake)
set(_tls ${CMAKE_CURRENT_SOURCE_DIR}/libtls)
set(_tls_defs MBEDTLS_USER_CONFIG_FILE="tls_mbedtls_config.h"
  TF_PSA_CRYPTO_USER_CONFIG_FILE="tls_crypto_config.h")
set(_mbed_inc ${ZUZUOS_MBEDTLS_SRC}/include ${ZUZUOS_MBEDTLS_SRC}/tf-psa-crypto/include
  ${ZUZUOS_MBEDTLS_SRC}/tf-psa-crypto/drivers/builtin/include ${_tls}/config)
zuzu_add_library(mbedtls LIBC newlib NOINSTALL SOURCES ${ZUZUOS_MBEDTLS_C})
target_include_directories(zuzu_mbedtls_newlib PRIVATE ${_mbed_inc} ${ZUZUOS_MBEDTLS_SRC}/library
  ${ZUZUOS_MBEDTLS_SRC}/tf-psa-crypto/core ${ZUZUOS_MBEDTLS_SRC}/tf-psa-crypto/dispatch
  ${ZUZUOS_MBEDTLS_SRC}/tf-psa-crypto/drivers/builtin/src
  ${ZUZUOS_MBEDTLS_SRC}/tf-psa-crypto/extras ${ZUZUOS_MBEDTLS_SRC}/tf-psa-crypto/platform
  ${ZUZUOS_MBEDTLS_SRC}/tf-psa-crypto/utilities)
target_compile_options(zuzu_mbedtls_newlib PRIVATE -w)
zuzu_add_library(tls LIBC newlib NOINSTALL SOURCES libtls/src/tls.c INCLUDE libtls/include
  DEPS mbedtls net rnd time)
target_include_directories(zuzu_tls_newlib SYSTEM PRIVATE ${_mbed_inc})
foreach(_t zuzu_mbedtls_newlib zuzu_tls_newlib)
  target_compile_definitions(${_t} PRIVATE ${_tls_defs})
  set_target_properties(${_t} PROPERTIES EXCLUDE_FROM_ALL ON)
endforeach()
