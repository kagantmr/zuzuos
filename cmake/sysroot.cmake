# cmake/sysroot.cmake - the installed zuzuOS sysroot, for programs built outside
# this tree.
#
#   cmake --build build/<preset> --target sysroot      installs to build/<preset>/os/sysroot
#
#   include/                  ABI and common headers, include/lib<name>/ per library,
#                             zuzuos/config.h
#   lib/                      zlibc libraries (libc.a, libzuzu.a, ...), crt0.o, user.ld
#   lib/newlib/               the newlib builds, libposix.a and crt0.o
#   lib/cmake/ZuzuOS/         ZuzuOSConfig.cmake: zuzu::<lib> targets, zuzu_add_program()
#   share/cmake/zuzu.cmake    toolchain file
#
# Out of tree:
#   cmake -DCMAKE_TOOLCHAIN_FILE=<sysroot>/share/cmake/zuzu.cmake ...
#   find_package(ZuzuOS REQUIRED)
#   zuzu_add_program(hello SOURCES hello.c LIBS zuzu::util)

include(CMakePackageConfigHelpers)
set(_cmake_dir lib/cmake/ZuzuOS)

function(_zuzuos_install_library tgt libc)
  if(libc STREQUAL "newlib")
    set(_dest lib/newlib)
  else()
    set(_dest lib)
  endif()
  install(TARGETS ${tgt} EXPORT ZuzuOS ARCHIVE DESTINATION ${_dest})
  set_property(GLOBAL APPEND PROPERTY ZUZUOS_INSTALL_TARGETS ${tgt})
endfunction()

function(_zuzuos_sysroot)
  install(DIRECTORY ${ZUZU_INCLUDE_DIR}/ DESTINATION include)
  install(FILES ${ZUZUOS_CONFIG_H} DESTINATION include/zuzuos)
  install(FILES ${ZUZUOS_USER_LD} DESTINATION lib)
  install(FILES $<TARGET_OBJECTS:zuzu_crt0> DESTINATION lib RENAME crt0.o)
  install(FILES $<TARGET_OBJECTS:zuzu_crt0_newlib> DESTINATION lib/newlib RENAME crt0.o)
  install(EXPORT ZuzuOS NAMESPACE zuzu:: DESTINATION ${_cmake_dir} FILE ZuzuOSTargets.cmake)

  configure_file(${CMAKE_SOURCE_DIR}/cmake/ZuzuOSConfig.cmake.in
    ${CMAKE_BINARY_DIR}/ZuzuOSConfig.cmake @ONLY)
  write_basic_package_version_file(${CMAKE_BINARY_DIR}/ZuzuOSConfigVersion.cmake
    VERSION ${PROJECT_VERSION} COMPATIBILITY SameMinorVersion ARCH_INDEPENDENT)
  install(FILES ${CMAKE_BINARY_DIR}/ZuzuOSConfig.cmake ${CMAKE_BINARY_DIR}/ZuzuOSConfigVersion.cmake
    ${CMAKE_SOURCE_DIR}/cmake/ZuzuProgram.cmake
    DESTINATION ${_cmake_dir})

  configure_file(${CMAKE_SOURCE_DIR}/cmake/zuzu.cmake.in ${CMAKE_BINARY_DIR}/zuzu.cmake @ONLY)
  install(FILES ${CMAKE_BINARY_DIR}/zuzu.cmake ${ZUZU_TOOLCHAIN_FILE} DESTINATION share/cmake)

  get_property(_tgts GLOBAL PROPERTY ZUZUOS_INSTALL_TARGETS)
  add_custom_target(sysroot
    COMMAND ${CMAKE_COMMAND} --install ${CMAKE_BINARY_DIR} --prefix ${CMAKE_BINARY_DIR}/sysroot
    DEPENDS ${_tgts} zuzu_crt0 zuzu_crt0_newlib
    COMMENT "Installing the sysroot in ${CMAKE_BINARY_DIR}/sysroot"
    VERBATIM)
endfunction()
