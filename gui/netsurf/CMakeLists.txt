# gui/netsurf - the NetSurf browser on the zuzuOS framebuffer. scripts/netsurf.sh
# fetches NetSurf and its libraries at pinned tags, applies patches/ and
# cross-builds them with the newlib toolchain; this links the zuzuOS frontend
# against the result and puts its resources in /system/netsurf on the SD card.

set(_ns_src ${CMAKE_SOURCE_DIR}/build/netsurf-src)
set(_ns_out ${CMAKE_CURRENT_BINARY_DIR}/out)
set(_ns_lib ${_ns_out}/prefix/lib)
set(_compat ${CMAKE_CURRENT_SOURCE_DIR}/compat)

set(_ns_cflags ${ZUZU_USER_ISA} ${ZUZU_CPUFLAGS} ${ZUZU_USER_FP} -O2 -g
  -ffunction-sections -fdata-sections
  -D_POSIX_C_SOURCE=200809L -D_XOPEN_SOURCE=700 -D_DEFAULT_SOURCE -D_GNU_SOURCE
  -D__zuzu__ -w -I${_compat})
foreach(_d IN LISTS ZUZU_INCLUDE_DIR ZUZUOS_INCLUDES_newlib)
  list(APPEND _ns_cflags -I${_d})
endforeach()
string(JOIN " " _ns_cflags ${_ns_cflags})

find_program(ZUZUOS_GMAKE NAMES gmake make REQUIRED)
file(GLOB _ns_patches CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/patches/*.patch)
set(_ns_archives nsfb css dom hubbub parserutils wapcaplet nsgif nsbmp nsutils nspsl
  svgtiny expat utf8proc png jpeg webpdecoder freetype z)
list(TRANSFORM _ns_archives PREPEND ${_ns_lib}/lib)
list(TRANSFORM _ns_archives APPEND .a)
add_custom_command(
  OUTPUT ${_ns_out}/libnetsurf.a
  BYPRODUCTS ${_ns_archives}
  COMMAND ${CMAKE_COMMAND} -E env MAKE=${ZUZUOS_GMAKE}
          CMAKE=${CMAKE_COMMAND}
          ${CMAKE_SOURCE_DIR}/scripts/netsurf.sh ${_ns_src} ${_ns_out} ${ZUZU_CROSS}
          ${ZUZU_NEWLIB_TRIPLE} ${CMAKE_CURRENT_SOURCE_DIR}/patches "${_ns_cflags}"
  DEPENDS ${CMAKE_SOURCE_DIR}/scripts/netsurf.sh ${_ns_patches}
  COMMENT "NetSurf: fetch, patch and cross-build"
  VERBATIM USES_TERMINAL)
add_custom_target(netsurf-libs DEPENDS ${_ns_out}/libnetsurf.a)

list(GET _ns_archives 0 _nsfb)
list(SUBLIST _ns_archives 1 -1 _ns_rest)
zuzu_add_program(netsurf
  LIBC newlib
  LIBS zuzu::dev zuzu::net zuzu::rnd zuzu::tls zuzu::zgfx
  SOURCES clipboard.c entropy.c http.c iconv.c path.c resolve.c surface.c
  LINK -Wl,--gc-sections -Wl,--start-group ${_ns_out}/libnetsurf.a
       -Wl,--whole-archive ${_nsfb} -Wl,--no-whole-archive ${_ns_rest} -lm -Wl,--end-group)
add_dependencies(netsurf netsurf-libs)
target_compile_definitions(netsurf PRIVATE __zuzu__ _GNU_SOURCE)
target_compile_options(netsurf PRIVATE -Wno-unused-parameter)
target_include_directories(netsurf PRIVATE
  ${_ns_src}/netsurf ${_ns_src}/netsurf/include ${_ns_src}/netsurf/frontends
  ${_ns_src}/libnsfb/src ${_ns_src}/libnsfb/include ${_ns_out}/prefix/include
  ${_ns_out}/prefix/include/freetype2 ${_compat})
set_target_properties(netsurf PROPERTIES ZUZUOS_SD_COPY
  "system/netsurf=${_ns_out}/res;system/netsurf=${CMAKE_CURRENT_SOURCE_DIR}/res")
