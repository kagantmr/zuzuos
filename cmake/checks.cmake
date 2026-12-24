# cmake/checks.cmake - source checks.
#
#   sep-check    fail if userland names a kernel header (only abi/, common/ and
#                lib/ are on its include path, so this catches a leak early)
#   doc-check    strict docs over docs/doc-scope (@file, doxygen, clang)
#   doc-report   the same checks for one path not yet in scope: DIR=<path> in the environment
#   docs-site    regenerate the zuzu-docs Reference into ZUZU_DOCS_OUT (zuzu and zuzuOS headers)

set(_sep_dirs "lib drivers services shell gui utils apps tests")
add_custom_target(sep-check
  COMMAND sh -c "hits=$(grep -rnE --include='*.c' --include='*.h' --include='*.S' \
'#include [<\"](core|kernel|drivers|klib|generated|config|arch|arch_impl)/' ${_sep_dirs}); \
if [ -n \"$hits\" ]; then echo 'sep-check: userland includes kernel headers:'; echo \"$hits\"; exit 1; fi; \
echo 'sep-check: clean'"
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  VERBATIM)

set(_doc_u -ffreestanding -I${ZUZU_INCLUDE_DIR})
foreach(_d IN LISTS ZUZUOS_INCLUDES_zlibc)
  list(APPEND _doc_u -I${_d})
endforeach()
foreach(_l loop msg driver tty gfx log rnd time mbox block ztask net fs dev util posix lvgl)
  foreach(_t zuzu_${_l} zuzu_${_l}_newlib)
    if(TARGET ${_t})
      list(APPEND _doc_u "$<LIST:TRANSFORM,$<TARGET_PROPERTY:${_t},INTERFACE_INCLUDE_DIRECTORIES>,PREPEND,-I>")
      break()
    endif()
  endforeach()
endforeach()
list(APPEND _doc_u -include ${ZUZUOS_CONFIG_H})
file(GENERATE OUTPUT ${CMAKE_BINARY_DIR}/doc-uflags CONTENT "$<JOIN:${_doc_u}, >")

file(STRINGS ${CMAKE_SOURCE_DIR}/docs/doc-scope _doc_scope REGEX "^[^#]")
list(TRANSFORM _doc_scope STRIP)
list(FILTER _doc_scope EXCLUDE REGEX "^$")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/docs/doc-scope)

set(_doc_check ${CMAKE_COMMAND} -E env ARCH=${ZUZU_ARCH}
  sh ${ZUZU_SOURCE_DIR}/scripts/doc_check.sh ${CMAKE_BINARY_DIR}/doc-uflags ${CMAKE_BINARY_DIR}/doc-uflags)
add_custom_target(doc-check
  COMMAND ${_doc_check} ${_doc_scope}
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  VERBATIM)
add_custom_target(doc-report
  COMMAND sh -c "[ -n \"$DIR\" ] || { echo 'doc-report: set DIR=<path>'; exit 1; }; exec \"$@\" \"$DIR\"" doc-report ${_doc_check}
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  VERBATIM)

set(ZUZU_DOCS_OUT ${CMAKE_SOURCE_DIR}/../zuzu-docs CACHE PATH "zuzu-docs checkout docs-site writes into")
add_custom_target(docs-site
  COMMAND sh scripts/docs_site.sh ${ZUZU_DOCS_OUT}
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  USES_TERMINAL
  COMMENT "Regenerating zuzu-docs pages"
  VERBATIM)
