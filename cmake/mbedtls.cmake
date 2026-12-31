# cmake/mbedtls.cmake - fetches the pinned Mbed TLS release into build/mbedtls-src.
#
# The release archive rather than a submodule: it carries the generated sources, which a git
# checkout would need Perl and Python packages to make. 4.1 is a long-term support branch,
# maintained until March 2029. Sets ZUZUOS_MBEDTLS_SRC and ZUZUOS_MBEDTLS_C.

set(_ver 4.1.2)
set(_sha 392215e5e4846df04e2f4c4516079303bd73edde837d8f3e68fb4d4d7ddf0126)
set(_dir ${CMAKE_SOURCE_DIR}/build/mbedtls-src)
set(ZUZUOS_MBEDTLS_SRC ${_dir}/mbedtls-${_ver})

if(NOT EXISTS ${_dir}/${_sha}.ok)
  message(STATUS "Fetching Mbed TLS ${_ver}")
  file(DOWNLOAD
    https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-${_ver}/mbedtls-${_ver}.tar.bz2
    ${_dir}/mbedtls-${_ver}.tar.bz2 EXPECTED_HASH SHA256=${_sha} TLS_VERIFY ON)
  file(REMOVE_RECURSE ${ZUZUOS_MBEDTLS_SRC})
  file(ARCHIVE_EXTRACT INPUT ${_dir}/mbedtls-${_ver}.tar.bz2 DESTINATION ${_dir})
  file(TOUCH ${_dir}/${_sha}.ok)
endif()

set(_c ${ZUZUOS_MBEDTLS_SRC}/tf-psa-crypto)
file(GLOB ZUZUOS_MBEDTLS_C
  ${ZUZUOS_MBEDTLS_SRC}/library/*.c ${_c}/core/*.c ${_c}/platform/*.c ${_c}/utilities/*.c
  ${_c}/extras/*.c ${_c}/drivers/builtin/src/*.c)
