function(ph_conan_install)
    set(options "")
    set(oneValueArgs CONANFILE BUILD_TYPE PROFILE CXX_STANDARD)
    set(multiValueArgs OPTIONS SETTINGS CONFIGS)
    cmake_parse_arguments(PH_CONAN "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})
    if(PH_CONAN_UNPARSED_ARGUMENTS)
        list(GET PH_CONAN_UNPARSED_ARGUMENTS 0 PH_CONAN_CONANFILE)
    endif()
    if(NOT PH_CONAN_CONANFILE)
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/conanfile.py")
            set(PH_CONAN_CONANFILE "${CMAKE_CURRENT_SOURCE_DIR}/conanfile.py")
        elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/conanfile.txt")
            set(PH_CONAN_CONANFILE "${CMAKE_CURRENT_SOURCE_DIR}/conanfile.txt")
        else()
            message(FATAL_ERROR "No conanfile found")
        endif()
    endif()
    find_program(
        PH_CONAN_CMD
        NAMES conan
        HINTS
            "$ENV{HOME}/.local/bin"
            "$ENV{HOME}/anaconda3/bin"
        REQUIRED
    )
    if(NOT IS_ABSOLUTE ${PH_CONAN_CONANFILE})
        get_filename_component(PH_CONAN_CONANFILE "${PH_CONAN_CONANFILE}" ABSOLUTE)
    endif()
    set(cmd
        ${PH_CONAN_CMD} install ${PH_CONAN_CONANFILE}
        -of ${CMAKE_BINARY_DIR}
        -c "tools.cmake.cmaketoolchain:user_presets="
        --build=missing
    )
    if(PH_CONAN_BUILD_TYPE)
        list(APPEND cmd -s build_type=${PH_CONAN_BUILD_TYPE})
    elseif(CMAKE_BUILD_TYPE)
        list(APPEND cmd -s build_type=${CMAKE_BUILD_TYPE})
    endif()
    if(PH_CONAN_CXX_STANDARD)
        list(APPEND cmd -s compiler.cppstd=${PH_CONAN_CXX_STANDARD})
    elseif(CMAKE_CXX_STANDARD)
        list(APPEND cmd -s compiler.cppstd=${CMAKE_CXX_STANDARD})
    endif()
    if(PH_CONAN_PROFILE)
        list(APPEND cmd -pr ${PH_CONAN_PROFILE})
    endif()
    foreach(opt ${PH_CONAN_OPTIONS})
        list(APPEND cmd -o ${opt})
    endforeach()
    foreach(setting ${PH_CONAN_SETTINGS})
        list(APPEND cmd -s ${setting})
    endforeach()
    foreach(config ${PH_CONAN_CONFIGS})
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

macro(ph_conan_bool output input)
    if(${input})
        set(${output} "True")
    else()
        set(${output} "False")
    endif()
endmacro()
