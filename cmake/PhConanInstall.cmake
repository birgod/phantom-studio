# Installs a conanfile's dependencies into a folder of its own,
# build/conan/<bundle> (the conanfile's folder relative to the source tree,
# plugins/PhantomOpenCV -> plugins-PhantomOpenCV; the root's is "root"), and
# points the calling directory's find_package at that folder.
#
# A folder per conanfile: each component finds the packages its own conanfile
# resolved, whatever another one resolved for the same name (PCL's libusb comes
# without the headers FTDI's has). That is also what lets an install be skipped:
# when nothing that decides its result has changed since the last one into the
# same folder, Conan does not run at all. A configure that rewrote every
# generated config would leave Ninja with a build.ninja forever older than what
# it was generated from. PH_CONAN_ALWAYS=ON installs regardless.
#
# Sets PH_CONAN_OUTPUT_DIR in the caller to the folder, for files a conanfile
# generates beside its configs (the editor's conan_qt.cmake). graph.json there
# is the graph the install resolved, package folders included: what
# tools/licenses/collect.py credits.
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
    ph_conan_output_dir("${conanfile_dir}" output_dir bundle)

    set(cmd
        ${PH_CONAN_CMD} install ${PH_CONAN_CONANFILE}
        -of ${output_dir}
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

    set(recipe_dirs "${CMAKE_SOURCE_DIR}/conan/recipes")
    set(plugins_dir "${CMAKE_SOURCE_DIR}/plugins")
    cmake_path(IS_PREFIX plugins_dir "${conanfile_dir}" in_plugins)
    if(in_plugins)
        list(APPEND recipe_dirs "${plugins_dir}/conan/recipes")
    endif()
    list(APPEND recipe_dirs "${conanfile_dir}/conan/recipes")

    # What decides the result: the command, the conanfile, the recipes it may
    # resolve to and Conan's own profiles and configuration. Editing the
    # conanfile reconfigures on the next build.
    file(SHA256 "${PH_CONAN_CONANFILE}" key)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${PH_CONAN_CONANFILE}")
    string(APPEND key ";${cmd}")
    foreach(recipe_dir IN LISTS recipe_dirs)
        _ph_conan_export_recipes("${recipe_dir}" recipes_hash)
        string(APPEND key ";${recipes_hash}")
    endforeach()
    _ph_conan_home_hash(home_hash)
    string(APPEND key ";${home_hash}")
    string(SHA256 key "${key}")

    # The graph the install resolved, beside its configs.
    set(graph_file "${output_dir}/graph.json")
    list(APPEND cmd --format=json)

    # The stamp: the key, then the package folders the generated configs point
    # into, which a cleared Conan cache takes away under an unchanged key.
    set(stamp "${output_dir}/ph-conan-install.stamp")
    set(installed FALSE)
    if(NOT PH_CONAN_ALWAYS AND EXISTS "${stamp}" AND EXISTS "${graph_file}")
        file(STRINGS "${stamp}" stamp_lines)
        list(POP_FRONT stamp_lines stamp_key)
        if(stamp_key STREQUAL key)
            set(installed TRUE)
            foreach(folder IN LISTS stamp_lines)
                if(NOT IS_DIRECTORY "${folder}")
                    set(installed FALSE)
                    break()
                endif()
            endforeach()
        endif()
    endif()

    if(NOT installed)
        file(REMOVE "${stamp}")
        file(MAKE_DIRECTORY "${output_dir}")
        execute_process(
            COMMAND ${cmd}
            WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
            RESULT_VARIABLE result
            OUTPUT_FILE "${graph_file}"
        )
        if(NOT result EQUAL 0)
            # A failed install's graph names packages that were never made.
            file(REMOVE "${graph_file}")
            message(FATAL_ERROR "Conan install failed")
        endif()
        set(stamp_content "${key}\n")
        file(GLOB data_files "${output_dir}/*-data.cmake")
        foreach(data_file IN LISTS data_files)
            file(STRINGS "${data_file}" folder_lines REGEX "_PACKAGE_FOLDER_[A-Z]+ \"")
            foreach(line IN LISTS folder_lines)
                if(line MATCHES "_PACKAGE_FOLDER_[A-Z]+ \"([^\"]+)\"")
                    string(APPEND stamp_content "${CMAKE_MATCH_1}\n")
                endif()
            endforeach()
        endforeach()
        file(WRITE "${stamp}" "${stamp_content}")
    endif()

    # PH_CONAN_GRAPH_DIR (relative to the build tree): each install's graph,
    # named for its bundle, for tools/ci/deps.py to store what it used.
    if(PH_CONAN_GRAPH_DIR)
        get_filename_component(graph_dir "${PH_CONAN_GRAPH_DIR}" ABSOLUTE
                               BASE_DIR "${CMAKE_BINARY_DIR}")
        file(MAKE_DIRECTORY "${graph_dir}")
        file(COPY_FILE "${graph_file}" "${graph_dir}/${bundle}.json")
    endif()

    # Each package this conanfile generated a config for is found in its
    # folder. Set as a variable of the calling directory, which comes before
    # the <Package>_DIR the cache keeps from whichever component found the
    # package first; the search path covers a name spelled in another case.
    file(GLOB configs RELATIVE "${output_dir}"
         "${output_dir}/*Config.cmake" "${output_dir}/*-config.cmake")
    get_cmake_property(cached CACHE_VARIABLES)
    list(FILTER cached INCLUDE REGEX "_DIR$")
    list(TRANSFORM cached TOLOWER OUTPUT_VARIABLE cached_lower)
    foreach(config IN LISTS configs)
        string(REGEX REPLACE "(Config|-config)\\.cmake$" "" package "${config}")
        set(${package}_DIR "${output_dir}" PARENT_SCOPE)
        string(TOLOWER "${package}_dir" lower)
        list(FIND cached_lower "${lower}" index)
        if(index GREATER_EQUAL 0)
            list(GET cached ${index} variable)
            set(${variable} "${output_dir}" PARENT_SCOPE)
        endif()
    endforeach()
    set(CMAKE_PREFIX_PATH "${output_dir};${CMAKE_PREFIX_PATH}" PARENT_SCOPE)
    set(PH_CONAN_OUTPUT_DIR "${output_dir}" PARENT_SCOPE)
endfunction()

# The folder ph_conan_install() installs the conanfile in CONANFILE_DIR into,
# and the bundle name it is named for (as tools/ci/deps.py names a bundle).
# graph.json in it is the graph that install resolved.
function(ph_conan_output_dir CONANFILE_DIR OUT_DIR OUT_BUNDLE)
    file(RELATIVE_PATH bundle "${CMAKE_SOURCE_DIR}" "${CONANFILE_DIR}")
    string(REPLACE "/" "-" bundle "${bundle}")
    if(NOT bundle)
        set(bundle "root")
    endif()
    set(${OUT_DIR} "${CMAKE_BINARY_DIR}/conan/${bundle}" PARENT_SCOPE)
    set(${OUT_BUNDLE} "${bundle}" PARENT_SCOPE)
endfunction()


# Exports the recipes kept in a folder of this repository to the local Conan
# cache, so a requirement that names one resolves to ours rather than to
# conancenter's, and returns a hash of the folder's recipes. The engine's,
# editor's and applications' recipes are in conan/recipes; those several
# plugins share (OpenCV, PCL) in plugins/conan/recipes, exported for a plugin's
# conanfile only; a dependency only one plugin uses keeps its recipe in that
# plugin's conan/recipes, next to the conanfile that requires it, and goes away
# with the plugin.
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
# the first install that may require one of its recipes, and each recipe only
# when it changed: an export is a Conan process each.
function(_ph_conan_export_recipes recipes_dir out_hash)
    string(SHA256 property "${recipes_dir}")
    set(property "PH_CONAN_RECIPES_${property}")
    get_property(done GLOBAL PROPERTY ${property} SET)
    if(done)
        get_property(hash GLOBAL PROPERTY ${property})
        set(${out_hash} "${hash}" PARENT_SCOPE)
        return()
    endif()

    set(hash "")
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
                set(recipe "${recipe_dir}/${CMAKE_MATCH_1}")
                file(GLOB_RECURSE recipe_files "${recipe}/*")
                list(SORT recipe_files)
                set(recipe_hash "${name}/${version}")
                foreach(recipe_file IN LISTS recipe_files)
                    file(SHA256 "${recipe_file}" file_hash)
                    string(APPEND recipe_hash ";${recipe_file}=${file_hash}")
                endforeach()
                string(SHA256 recipe_hash "${recipe_hash}")
                string(APPEND hash ";${recipe_hash}")
                set(stamp "${CMAKE_BINARY_DIR}/conan/exports/${name}-${version}")
                if(NOT PH_CONAN_ALWAYS AND EXISTS "${stamp}")
                    file(READ "${stamp}" previous)
                    if(previous STREQUAL recipe_hash)
                        set(version "")
                        continue()
                    endif()
                endif()
                execute_process(
                    COMMAND ${PH_CONAN_CMD} export "${recipe}"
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
    string(SHA256 hash "${hash}")
    set_property(GLOBAL PROPERTY ${property} "${hash}")
    set(${out_hash} "${hash}" PARENT_SCOPE)
endfunction()

# A hash of Conan's profiles and global configuration: a new compiler in the
# default profile changes every package, under the same conanfiles.
function(_ph_conan_home_hash out_hash)
    get_property(done GLOBAL PROPERTY PH_CONAN_HOME_HASH SET)
    if(NOT done)
        if(DEFINED ENV{CONAN_HOME})
            set(home "$ENV{CONAN_HOME}")
        elseif(DEFINED ENV{HOME})
            set(home "$ENV{HOME}/.conan2")
        else()
            set(home "$ENV{USERPROFILE}/.conan2")
        endif()
        file(GLOB_RECURSE files "${home}/profiles/*")
        list(APPEND files "${home}/global.conf")
        list(SORT files)
        set(hash "")
        foreach(file IN LISTS files)
            if(EXISTS "${file}")
                file(SHA256 "${file}" file_hash)
                string(APPEND hash ";${file}=${file_hash}")
            endif()
        endforeach()
        string(SHA256 hash "${hash}")
        set_property(GLOBAL PROPERTY PH_CONAN_HOME_HASH "${hash}")
    endif()
    get_property(hash GLOBAL PROPERTY PH_CONAN_HOME_HASH)
    set(${out_hash} "${hash}" PARENT_SCOPE)
endfunction()

macro(ph_conan_bool output input)
    if(${input})
        set(${output} "True")
    else()
        set(${output} "False")
    endif()
endmacro()
