# Run by an install (see ph_install_strip in cmake/PhInstall.cmake): strips
# every ELF file under PH_STRIP_DIR with PH_STRIP, when the install was asked
# to strip.

if(NOT CMAKE_INSTALL_DO_STRIP)
    return()
endif()

file(GLOB_RECURSE PH_STRIP_FILES LIST_DIRECTORIES false "${PH_STRIP_DIR}/*")
foreach(PH_STRIP_FILE IN LISTS PH_STRIP_FILES)
    if(IS_SYMLINK "${PH_STRIP_FILE}")
        continue()
    endif()
    file(READ "${PH_STRIP_FILE}" PH_STRIP_MAGIC LIMIT 4 HEX)
    if(NOT PH_STRIP_MAGIC STREQUAL "7f454c46")
        continue()
    endif()
    execute_process(COMMAND "${PH_STRIP}" "${PH_STRIP_FILE}"
        RESULT_VARIABLE PH_STRIP_RESULT ERROR_VARIABLE PH_STRIP_ERROR)
    if(NOT PH_STRIP_RESULT EQUAL 0)
        message(WARNING "Could not strip ${PH_STRIP_FILE}: ${PH_STRIP_ERROR}")
    endif()
endforeach()
