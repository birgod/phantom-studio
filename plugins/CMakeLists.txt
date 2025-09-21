file(GLOB SUB_DIRECTORIES CONFIGURE_DEPENDS ./*)

foreach(SUB_DIR ${SUB_DIRECTORIES})
    if(IS_DIRECTORY ${SUB_DIR})
        message(STATUS "Found and adding plugin: ${SUB_DIR}")
        add_subdirectory(${SUB_DIR})
    endif()
endforeach()
