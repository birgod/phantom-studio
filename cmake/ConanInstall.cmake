function(conan_install)
    set(options "")
    set(oneValueArgs CONANFILE BUILD_TYPE PROFILE CXX_STANDARD)
    set(multiValueArgs OPTIONS SETTINGS CONFIGS)
    cmake_parse_arguments(CONAN "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})
    if(CONAN_UNPARSED_ARGUMENTS)
        list(GET CONAN_UNPARSED_ARGUMENTS 0 CONAN_CONANFILE)
    endif()
    if(NOT CONAN_CONANFILE)
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/conanfile.py")
            set(CONAN_CONANFILE "${CMAKE_CURRENT_SOURCE_DIR}/conanfile.py")
        elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/conanfile.txt")
            set(CONAN_CONANFILE "${CMAKE_CURRENT_SOURCE_DIR}/conanfile.txt")
        else()
            message(FATAL_ERROR "No conanfile found")
        endif()
    endif()
    find_program(
        CONAN_CMD
        NAMES conan
        HINTS
            "$ENV{HOME}/.local/bin"
            "$ENV{HOME}/anaconda3/bin"
        REQUIRED
    )
    if(NOT IS_ABSOLUTE ${CONAN_CONANFILE})
        get_filename_component(CONAN_CONANFILE "${CONAN_CONANFILE}" ABSOLUTE)
    endif()
    set(cmd
        ${CONAN_CMD} install ${CONAN_CONANFILE}
        -of ${CMAKE_BINARY_DIR}
        -c "tools.cmake.cmaketoolchain:user_presets="
        --build=missing
    )
    if(CONAN_BUILD_TYPE)
        list(APPEND cmd -s build_type=${CONAN_BUILD_TYPE})
    elseif(CMAKE_BUILD_TYPE)
        list(APPEND cmd -s build_type=${CMAKE_BUILD_TYPE})
    endif()
    if(CONAN_CXX_STANDARD)
        list(APPEND cmd -s compiler.cppstd=${CONAN_CXX_STANDARD})
    elseif(CMAKE_CXX_STANDARD)
        list(APPEND cmd -s compiler.cppstd=${CMAKE_CXX_STANDARD})
    endif()
    if(CONAN_PROFILE)
        list(APPEND cmd -pr ${CONAN_PROFILE})
    endif()
    foreach(opt ${CONAN_OPTIONS})
        list(APPEND cmd -o ${opt})
    endforeach()
    foreach(setting ${CONAN_SETTINGS})
        list(APPEND cmd -s ${setting})
    endforeach()
    foreach(config ${CONAN_CONFIGS})
        list(APPEND cmd -c ${config})
    endforeach()
    execute_process(
        COMMAND ${cmd}
        WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
        RESULT_VARIABLE result
    )
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "Conan install failed")
    endif()
endfunction()

macro(conan_bool output input)
    if(${input})
        set(${output} "True")
    else()
        set(${output} "False")
    endif()
endmacro()
