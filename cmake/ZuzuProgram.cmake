# cmake/ZuzuProgram.cmake - zuzuOS libraries and programs.
#
#   zuzu_add_library(<name> SOURCES <src>... [INCLUDE <dir>...] [DEPS <lib>...]
#                    [LIBC zlibc|newlib] [NEWLIB_EXCLUDE <src>...] [NOINSTALL])
#   zuzu_add_program(<name> SOURCES <src>... [LIBC zlibc|newlib] [LIBS zuzu::<lib>...]
#                    [LINK <item>...])
#
# A library builds once per libc (or only for LIBC), as zuzu::<name> for zlibc and
# zuzu::newlib::<name> for newlib, each compiled against that libc's headers. DEPS
# names the libraries it calls into. A program sees the ABI headers, its libc,
# libzuzu, and the headers of the libraries in LIBS and their DEPS, nothing else.
# LINK items (archives, linker flags) come right after the program's objects.
#
# A program with C++ sources also gets its runtime. For zlibc that is libcxx, without
# exceptions or RTTI. For newlib it is the toolchain's libstdc++ with libcxxrt and
# libcxxthread under it: exceptions, RTTI, threads and std::filesystem.
#
# zlibc programs link -nostdlib: crt0, their objects, then their libraries with libc
# and libzuzu in one group, then libgcc. newlib programs link all of libposix (its
# syscall stubs), their libraries and libzuzu with newlib's libc in one group.
#
# Installed in the sysroot next to ZuzuOSConfig.cmake, which sets the variables
# below for it; in the tree, CMakeLists.txt does.
#   ZUZU_INCLUDE_DIR          ABI and common headers
#   ZUZU_CPUFLAGS ZUZU_USER_FP ZUZU_USER_ISA    code generation
#   ZUZUOS_OPT_LEVEL ZUZUOS_DEBUG ZUZUOS_CONFIG_H  zuzuOS config
#   ZUZUOS_USER_LD            user program linker script
#   ZUZUOS_INCLUDES_zlibc     libc and libzuzu headers
#   ZUZUOS_INCLUDES_newlib    libzuzu and libposix headers

function(_zuzu_libc_flags tgt libc)
  target_include_directories(${tgt} PRIVATE ${ZUZU_INCLUDE_DIR} ${ZUZUOS_INCLUDES_${libc}})
  if(libc STREQUAL "zlibc")
    if(ZUZUOS_DEBUG)
      set(_dbg -DDEBUG)
    else()
      set(_dbg -DNDEBUG)
    endif()
    target_compile_options(${tgt} PRIVATE
      -ffreestanding -nostdlib -O${ZUZUOS_OPT_LEVEL} -Wall -Wextra -Wshadow
      ${ZUZU_CPUFLAGS} -g ${ZUZU_USER_FP} "SHELL:-include ${ZUZUOS_CONFIG_H}" ${_dbg})
  else()
    target_compile_options(${tgt} PRIVATE
      -O${ZUZUOS_OPT_LEVEL} -Wall -Wextra ${ZUZU_USER_ISA} ${ZUZU_CPUFLAGS} -g ${ZUZU_USER_FP}
      "SHELL:-include ${ZUZUOS_CONFIG_H}"
      "$<$<COMPILE_LANGUAGE:C>:SHELL:-include newlib_compat.h>"
      $<$<COMPILE_LANGUAGE:C>:-DSSIZE_MAX=0x7fffffff>)
  endif()
  target_compile_options(${tgt} PRIVATE
    "$<$<COMPILE_LANGUAGE:CXX>:-std=c++23;-Wno-missing-field-initializers;-D_Static_assert=static_assert>")
  if(libc STREQUAL "zlibc")
    target_compile_options(${tgt} PRIVATE
      "$<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions;-fno-rtti;-fno-threadsafe-statics;-fno-use-cxa-atexit>")
  else()
    # The toolchain's libstdc++ is built without threads; libcxxrt supplies them.
    target_compile_options(${tgt} PRIVATE
      "$<$<COMPILE_LANGUAGE:CXX>:-D_GLIBCXX_HAS_GTHREADS=1;-D_GLIBCXX_USE_SCHED_YIELD=1>")
  endif()
endfunction()

# A directory holding libstdc++ without fs_dir.o, which libcxxrt replaces. Left in, a
# program that only uses remove_all() or copy() would get the toolchain's version.
function(_zuzu_libstdcxx_dir out)
  if(NOT ZUZUOS_LIBSTDCXX_DIR OR NOT EXISTS ${ZUZUOS_LIBSTDCXX_DIR}/libstdc++.a)
    set(_dir ${CMAKE_BINARY_DIR}/libstdcxx)
    execute_process(
      COMMAND ${CMAKE_CXX_COMPILER} ${ZUZU_USER_ISA} ${ZUZU_CPUFLAGS} ${ZUZU_USER_FP}
        -print-file-name=libstdc++.a
      OUTPUT_VARIABLE _lib OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
    file(MAKE_DIRECTORY ${_dir})
    configure_file(${_lib} ${_dir}/libstdc++.a COPYONLY)
    execute_process(COMMAND ${CMAKE_AR} d ${_dir}/libstdc++.a fs_dir.o
      COMMAND_ERROR_IS_FATAL ANY)
    set(ZUZUOS_LIBSTDCXX_DIR ${_dir} CACHE INTERNAL "")
  endif()
  set(${out} ${ZUZUOS_LIBSTDCXX_DIR} PARENT_SCOPE)
endfunction()

function(_zuzu_target out name libc)
  if(libc STREQUAL "newlib")
    set(${out} zuzu::newlib::${name} PARENT_SCOPE)
  else()
    set(${out} zuzu::${name} PARENT_SCOPE)
  endif()
endfunction()

# Every library <names> pull in, themselves included.
function(_zuzu_closure out libc)
  set(_todo ${ARGN})
  set(_seen)
  while(_todo)
    list(POP_FRONT _todo _n)
    if(_n IN_LIST _seen)
      continue()
    endif()
    list(APPEND _seen ${_n})
    _zuzu_target(_t ${_n} ${libc})
    if(NOT TARGET ${_t})
      message(FATAL_ERROR "zuzuOS library '${_n}' has no ${libc} build (${_t})")
    endif()
    get_target_property(_deps ${_t} ZUZU_DEPS)
    if(_deps)
      list(APPEND _todo ${_deps})
    endif()
  endwhile()
  set(${out} ${_seen} PARENT_SCOPE)
endfunction()

function(_zuzu_lib_includes tgt libc)
  foreach(_n IN LISTS ARGN)
    _zuzu_target(_t ${_n} ${libc})
    target_include_directories(${tgt} PRIVATE $<TARGET_PROPERTY:${_t},INTERFACE_INCLUDE_DIRECTORIES>)
  endforeach()
endfunction()

function(zuzu_add_library name)
  cmake_parse_arguments(PARSE_ARGV 1 A "NOINSTALL" "LIBC" "SOURCES;INCLUDE;DEPS;NEWLIB_EXCLUDE")
  set(_libcs ${A_LIBC})
  if(NOT _libcs)
    set(_libcs zlibc newlib)
  endif()
  set(_inc)
  foreach(_d IN LISTS A_INCLUDE)
    cmake_path(ABSOLUTE_PATH _d)
    list(APPEND _inc ${_d})
  endforeach()

  foreach(_libc IN LISTS _libcs)
    if(_libc STREQUAL "newlib")
      set(_tgt zuzu_${name}_newlib)
      set(_export newlib::${name})
      set(_srcs)
      foreach(_s IN LISTS A_SOURCES)
        cmake_path(ABSOLUTE_PATH _s OUTPUT_VARIABLE _abs)
        set(_skip FALSE)
        foreach(_x IN LISTS A_NEWLIB_EXCLUDE)
          cmake_path(ABSOLUTE_PATH _x)
          if(_abs STREQUAL _x)
            set(_skip TRUE)
          endif()
        endforeach()
        if(NOT _skip)
          list(APPEND _srcs ${_s})
        endif()
      endforeach()
    else()
      set(_tgt zuzu_${name})
      set(_export ${name})
      set(_srcs ${A_SOURCES})
    endif()

    add_library(${_tgt} STATIC ${_srcs})
    add_library(zuzu::${_export} ALIAS ${_tgt})
    set_target_properties(${_tgt} PROPERTIES
      OUTPUT_NAME ${name}
      ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib/${_libc}
      EXPORT_NAME ${_export}
      ZUZU_DEPS "${A_DEPS}"
      EXPORT_PROPERTIES ZUZU_DEPS)
    foreach(_d IN LISTS _inc)
      target_include_directories(${_tgt} INTERFACE $<BUILD_INTERFACE:${_d}>)
    endforeach()
    target_include_directories(${_tgt} INTERFACE $<INSTALL_INTERFACE:include/lib${name}>)
    target_include_directories(${_tgt} PRIVATE ${_inc})
    _zuzu_libc_flags(${_tgt} ${_libc})
    if(A_DEPS)
      _zuzu_closure(_closure ${_libc} ${A_DEPS})
      _zuzu_lib_includes(${_tgt} ${_libc} ${_closure})
    endif()

    if(NOT A_NOINSTALL AND COMMAND _zuzuos_install_library)
      _zuzuos_install_library(${_tgt} ${_libc})
    endif()
  endforeach()

  if(NOT A_NOINSTALL AND COMMAND _zuzuos_install_library)
    foreach(_d IN LISTS _inc)
      install(DIRECTORY ${_d}/ DESTINATION include/lib${name})
    endforeach()
  endif()
endfunction()

function(zuzu_add_program name)
  cmake_parse_arguments(PARSE_ARGV 1 A "" "LIBC" "SOURCES;LIBS;LINK")
  set(_libc ${A_LIBC})
  if(NOT _libc)
    set(_libc zlibc)
  endif()
  if(NOT _libc MATCHES "^(zlibc|newlib)$")
    message(FATAL_ERROR "zuzu_add_program(${name}): LIBC is zlibc or newlib, not '${_libc}'")
  endif()
  set(_libs)
  foreach(_l IN LISTS A_LIBS)
    string(REGEX REPLACE "^zuzu::(newlib::)?" "" _l ${_l})
    list(APPEND _libs ${_l})
  endforeach()

  set(_cxx FALSE)
  if("${A_SOURCES}" MATCHES "\\.(cpp|cc|cxx)(;|$)")
    set(_cxx TRUE)
    if(_libc STREQUAL "newlib")
      list(APPEND _libs cxxthread)
    else()
      list(APPEND _libs cxx)
    endif()
  endif()

  add_executable(${name} ${A_SOURCES})
  set_property(GLOBAL APPEND PROPERTY ZUZUOS_PROGRAMS ${name})
  set_target_properties(${name} PROPERTIES SUFFIX .elf LINK_DEPENDS ${ZUZUOS_USER_LD})
  if(ZUZUOS_PROGRAM_DIR)
    set_target_properties(${name} PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${ZUZUOS_PROGRAM_DIR})
  endif()
  _zuzu_libc_flags(${name} ${_libc})

  set(_closure)
  if(_libs)
    _zuzu_closure(_closure ${_libc} ${_libs})
    _zuzu_lib_includes(${name} ${_libc} ${_closure})
  endif()

  if(_libc STREQUAL "zlibc")
    _zuzu_closure(_rt zlibc ${_closure} c)
    set(_group)
    foreach(_n IN LISTS _rt ITEMS zuzu)
      _zuzu_target(_t ${_n} zlibc)
      list(APPEND _group $<LINK_ONLY:${_t}>)
    endforeach()
    if(NOT ZUZUOS_LIBGCC)
      execute_process(
        COMMAND ${CMAKE_C_COMPILER} ${ZUZU_CPUFLAGS} ${ZUZU_USER_FP} -print-libgcc-file-name
        OUTPUT_VARIABLE _libgcc OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
      set(ZUZUOS_LIBGCC ${_libgcc} CACHE INTERNAL "")
    endif()
    target_link_options(${name} PRIVATE -nostdlib -T ${ZUZUOS_USER_LD})
    target_link_libraries(${name} PRIVATE zuzu::crt0 ${A_LINK}
      -Wl,--start-group ${_group} -Wl,--end-group ${ZUZUOS_LIBGCC})
  else()
    _zuzu_closure(_rt newlib ${_closure} posix)
    list(REMOVE_ITEM _rt posix)
    set(_whole $<LINK_ONLY:zuzu::newlib::posix>)
    if(_cxx)
      list(REMOVE_ITEM _rt cxxrt)
      list(APPEND _whole $<LINK_ONLY:zuzu::newlib::cxxrt>)
      _zuzu_libstdcxx_dir(_dir)
      target_link_options(${name} PRIVATE -L${_dir})
    endif()
    set(_group)
    foreach(_n IN LISTS _rt ITEMS zuzu)
      _zuzu_target(_t ${_n} newlib)
      list(APPEND _group $<LINK_ONLY:${_t}>)
    endforeach()
    target_link_options(${name} PRIVATE -nostartfiles -T ${ZUZUOS_USER_LD}
      ${ZUZU_USER_ISA} ${ZUZU_CPUFLAGS} ${ZUZU_USER_FP})
    target_link_libraries(${name} PRIVATE zuzu::newlib::crt0 ${A_LINK}
      -Wl,--whole-archive ${_whole} -Wl,--no-whole-archive
      -Wl,--start-group ${_group} -lc -Wl,--end-group)
  endif()
endfunction()
