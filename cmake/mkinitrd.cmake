# cmake/mkinitrd.cmake - cmake -P script: pack an initrd.
#   -DOUT=<cpio> -DMANIFEST=<boot.manifest> -DZXF_DIR=<dir> -DPROGS=<a,b,...>
#   -DROOT=<initrdroot> -DCPIO=<cpio>

get_filename_component(_dir ${OUT} DIRECTORY)
get_filename_component(_name ${OUT} NAME_WE)
set(_stage ${_dir}/${_name}.d)
file(REMOVE_RECURSE ${_stage})
file(MAKE_DIRECTORY ${_stage}/bin)
string(REPLACE "," ";" PROGS "${PROGS}")
foreach(_p IN LISTS PROGS)
  file(COPY_FILE ${ZXF_DIR}/${_p}.zxf ${_stage}/bin/${_p})
endforeach()
file(COPY_FILE ${MANIFEST} ${_stage}/boot.manifest)
if(IS_DIRECTORY ${ROOT})
  file(COPY ${ROOT}/ DESTINATION ${_stage})
endif()
execute_process(
  COMMAND sh -c "find . -not -name '.' | sort | '${CPIO}' -o -H newc > '${OUT}' 2>/dev/null"
  WORKING_DIRECTORY ${_stage}
  COMMAND_ERROR_IS_FATAL ANY)
list(LENGTH PROGS _n)
message(STATUS "CPIO ${OUT} (${_n} program(s))")
