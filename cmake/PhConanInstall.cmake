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
    get_filename_component(conanfile_dir "${PH_CONAN_CONANFILE}" DIRECTORY)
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

    _ph_conan_export_recipes("${CMAKE_SOURCE_DIR}/conan/recipes")
    set(plugins_dir "${CMAKE_SOURCE_DIR}/plugins")
    cmake_path(IS_PREFIX plugins_dir "${conanfile_dir}" in_plugins)
    if(in_plugins)
        _ph_conan_export_recipes("${plugins_dir}/conan/recipes")
    endif()
    _ph_conan_export_recipes("${conanfile_dir}/conan/recipes")
    # PH_CONAN_GRAPH_DIR (relative to the build tree): each install's graph,
    # named for its conanfile's folder (plugins-PhantomOpenCV), for
    # tools/ci/deps.py to store what it used.
    set(graph_output "")
    if(PH_CONAN_GRAPH_DIR)
        file(RELATIVE_PATH bundle "${CMAKE_SOURCE_DIR}" "${conanfile_dir}")
        string(REPLACE "/" "-" bundle "${bundle}")
        if(NOT bundle)
            set(bundle "root")
        endif()
        get_filename_component(graph_dir "${PH_CONAN_GRAPH_DIR}" ABSOLUTE
                               BASE_DIR "${CMAKE_BINARY_DIR}")
        file(MAKE_DIRECTORY "${graph_dir}")
        list(APPEND cmd --format=json)
        set(graph_output OUTPUT_FILE "${graph_dir}/${bundle}.json")
    endif()
    execute_process(
        COMMAND ${cmd}
        WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
        RESULT_VARIABLE result
        ${graph_output}
    )
    if(NOT result EQUAL 0)
        # A failed install's graph names packages that were never made.
        if(PH_CONAN_GRAPH_DIR)
            file(REMOVE "${graph_dir}/${bundle}.json")
        endif()
        message(FATAL_ERROR "Conan install failed")
    endif()
endfunction()


# Exports the recipes kept in a folder of this repository to the local Conan
# cache, so a requirement that names one resolves to ours rather than to
# conancenter's. The engine's, editor's and applications' recipes are in
# conan/recipes; those several plugins share (OpenCV, PCL) in
# plugins/conan/recipes, exported for a plugin's conanfile only; a dependency
# only one plugin uses keeps its recipe in that plugin's conan/recipes, next to
# the conanfile that requires it, and goes away with the plugin.
#
# Laid out as conan-center-index is, which lets a recipe be copied over as is:
#
#   conan/recipes/<name>/config.yml              version -> folder
#   conan/recipes/<name>/<folder>/conanfile.py
#
# Exported, not served as a local-recipes-index remote: the cache is looked in
# before any remote, so a recipe already downloaded from conancenter would keep
# winning. An export lands in the cache as the newest revision, which is the one
# an install resolves to. Each folder is exported once per configure, ahead of
# the first install that may require one of its recipes.
function(_ph_conan_export_recipes recipes_dir)
    get_property(exported GLOBAL PROPERTY PH_CONAN_RECIPES_EXPORTED)
    if("${recipes_dir}" IN_LIST exported OR NOT IS_DIRECTORY "${recipes_dir}")
        return()
    endif()
    set_property(GLOBAL APPEND PROPERTY PH_CONAN_RECIPES_EXPORTED "${recipes_dir}")

    file(GLOB configs "${recipes_dir}/*/config.yml")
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
                # Exported again only when the recipe changed: an export is a
                # Conan process each, and a configure ran all of them every
                # time. PH_CONAN_ALWAYS=ON exports regardless (a cleared cache).
                set(recipe "${recipe_dir}/${CMAKE_MATCH_1}")
                file(GLOB_RECURSE recipe_files "${recipe}/*")
                list(SORT recipe_files)
                set(recipe_hash "${name}/${version}")
                foreach(recipe_file IN LISTS recipe_files)
                    file(SHA256 "${recipe_file}" file_hash)
                    string(APPEND recipe_hash ";${recipe_file}=${file_hash}")
                endforeach()
                string(SHA256 recipe_hash "${recipe_hash}")
                set(stamp "${CMAKE_BINARY_DIR}/conan-stamps/export-${name}-${version}")
                if(NOT PH_CONAN_ALWAYS AND EXISTS "${stamp}")
                    file(READ "${stamp}" previous)
                    if(previous STREQUAL recipe_hash)
                        set(version "")
                        continue()
                    endif()
                endif()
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
                file(WRITE "${stamp}" "${recipe_hash}")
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
