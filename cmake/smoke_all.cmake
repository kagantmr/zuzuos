# cmake/smoke_all.cmake - cmake -P script: configure, build and smoke every
# configure preset in turn. -DSOURCE_DIR=<zuzuOS tree>.

execute_process(COMMAND ${CMAKE_COMMAND} --list-presets=configure
  WORKING_DIRECTORY ${SOURCE_DIR}
  OUTPUT_VARIABLE _out COMMAND_ERROR_IS_FATAL ANY)
string(REGEX MATCHALL "\"[^\"]+\"" _presets "${_out}")
foreach(_p IN LISTS _presets)
  string(REPLACE "\"" "" _p ${_p})
  message(STATUS "smoke-all: ${_p}")
  execute_process(COMMAND ${CMAKE_COMMAND} --preset ${_p}
    WORKING_DIRECTORY ${SOURCE_DIR} COMMAND_ERROR_IS_FATAL ANY)
  execute_process(COMMAND ${CMAKE_COMMAND} --build --preset ${_p} --target smoke
    WORKING_DIRECTORY ${SOURCE_DIR} COMMAND_ERROR_IS_FATAL ANY)
endforeach()
