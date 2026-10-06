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
    _ph_conan_export_recipes()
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
    # Dependencies are built for the macOS the application is, not for the one
    # this machine happens to run: left unsaid, Conan builds for the newest
    # the SDK knows, and what links them runs nowhere older.
    if(APPLE AND CMAKE_OSX_DEPLOYMENT_TARGET)
        list(APPEND cmd -s os.version=${CMAKE_OSX_DEPLOYMENT_TARGET})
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

# Exports the recipes kept in this repository to the local Conan cache, so a
# requirement that names one resolves to ours rather than to conancenter's.
#
# Laid out as conan-center-index is, which lets a recipe be copied over as is:
#
#   conan/recipes/<name>/config.yml              version -> folder
#   conan/recipes/<name>/<folder>/conanfile.py
#
# Exported, not served as a local-recipes-index remote: the cache is looked in
# before any remote, so a recipe already downloaded from conancenter would keep
# winning. An export lands in the cache as the newest revision, which is the one
# an install resolves to. Done once per configure, ahead of the first install,
# because any conanfile in the tree may require one of these.
function(_ph_conan_export_recipes)
    get_property(exported GLOBAL PROPERTY PH_CONAN_RECIPES_EXPORTED)
    if(exported)
        return()
    endif()
    set_property(GLOBAL PROPERTY PH_CONAN_RECIPES_EXPORTED TRUE)

    file(GLOB configs "${CMAKE_SOURCE_DIR}/conan/recipes/*/config.yml")
    foreach(config IN LISTS configs)
        get_filename_component(recipe_dir "${config}" DIRECTORY)
        get_filename_component(name "${recipe_dir}" NAME)

        # config.yml is two levels of mapping and nothing else, so it is read
        # line by line rather than through a YAML parser.
        file(STRINGS "${config}" lines)
        set(version "")
        foreach(line IN LISTS lines)
            if(line MATCHES "^  [\"']?([^\"':]+)[\"']?:[ \t]*$")
                set(version "${CMAKE_MATCH_1}")
            elseif(version AND line MATCHES "^    folder:[ \t]*[\"']?([^\"' \t]+)")
                execute_process(
                    COMMAND ${PH_CONAN_CMD} export "${recipe_dir}/${CMAKE_MATCH_1}"
                            --name ${name} --version ${version}
                    RESULT_VARIABLE result
                    OUTPUT_VARIABLE output
                    ERROR_VARIABLE output
                )
                if(NOT result EQUAL 0)
                    message(FATAL_ERROR
                        "Conan export of ${name}/${version} failed:\n${output}")
                endif()
                message(STATUS "Conan local recipe: ${name}/${version}")
                set(version "")
            endif()
        endforeach()
    endforeach()
endfunction()

macro(ph_conan_bool output input)
    if(${input})
        set(${output} "True")
    else()
        set(${output} "False")
    endif()
endmacro()
