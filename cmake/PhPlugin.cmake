# ph_add_plugin() -- builds a plugin into a bundle directory.
#
# A plugin is a directory with a plugin.toml, not a bare shared object (see
# PLUGIN_DESIGN.md). The manifest is the single source of truth for the
# plugin's identity and dependencies: this file reads it rather than having
# each CMakeLists repeat the same facts.
#
#   ph_add_plugin(Mujoco
#       LINK    mujoco::mujoco pugixml::pugixml
#       NO_VENDOR_DEPS)          # opt out of copying third-party libs in
#
# RUNTIME_DIRS names where the third-party libraries to copy in are, for a
# platform with no rpath to say so: on Windows a DLL is found beside the module,
# on PATH or nowhere, and an SDK's is usually on none of them.
#
# RUNTIME_FILES are libraries the plugin opens itself at run time rather than
# links (a runtime another library dlopens by path). They go beside the
# module with their licences like the vendored ones, but are not preloaded.
#
# PRELOADS are libraries the bundle carries somewhere of its own, relative to
# it (or absolute, for a build that uses the machine's), mapped before the
# module and ahead of the vendored ones: a library that only works from where
# the rest of it is, as an interpreter beside its standard library.
#
# LICENSES are <name>=<file or folder>: licences of what the bundle carries
# that the build cannot find for itself. Everything from the plugin's conan
# graph, and every licenses/ folder above a vendored library, already is (see
# tools/licenses/collect.py); this is for an SDK that keeps its text elsewhere.
#
# Everything else is derived: the PH_ENABLE_<ID> option, the target name, the
# source glob, the output layout, the rpath, the staged manifest and the test
# subdirectory.

find_package(Python3 QUIET COMPONENTS Interpreter)

# The tag PhPluginManifest::platformTag() will look for at runtime. The two must
# agree, so keep them in step.
function(ph_platform_tag OUTPUT_VARIABLE)
    if(WIN32)
        set(PH_OS "windows")
    elseif(APPLE)
        set(PH_OS "macos")
    elseif(UNIX)
        set(PH_OS "linux")
    else()
        set(PH_OS "unknown")
    endif()

    set(PH_PROCESSOR "${CMAKE_SYSTEM_PROCESSOR}")
    if(CMAKE_OSX_ARCHITECTURES)
        set(PH_PROCESSOR "${CMAKE_OSX_ARCHITECTURES}")
    endif()
    string(TOLOWER "${PH_PROCESSOR}" PH_PROCESSOR)

    if(PH_PROCESSOR MATCHES "^(aarch64|arm64)$")
        set(PH_ARCH "arm64")
    elseif(PH_PROCESSOR MATCHES "^(x86_64|amd64)$")
        set(PH_ARCH "x64")
    else()
        set(PH_ARCH "unknown")
    endif()

    set(${OUTPUT_VARIABLE} "${PH_OS}-${PH_ARCH}" PARENT_SCOPE)
endfunction()

# Reads <dir>/plugin.toml into PH_PLUGIN_* variables in the caller's scope.
function(ph_read_plugin_manifest MANIFEST_DIR)
    set(MANIFEST "${MANIFEST_DIR}/plugin.toml")
    if(NOT EXISTS "${MANIFEST}")
        message(FATAL_ERROR "No plugin.toml in ${MANIFEST_DIR}")
    endif()
    if(NOT Python3_Interpreter_FOUND)
        message(FATAL_ERROR
            "A Python 3.11+ interpreter is required to read plugin manifests")
    endif()

    get_filename_component(MANIFEST_NAME "${MANIFEST_DIR}" NAME)
    set(GENERATED "${CMAKE_BINARY_DIR}/plugin-manifests/${MANIFEST_NAME}.cmake")

    execute_process(
        COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/tools/plugin/manifest.py"
                "${MANIFEST}" "${GENERATED}"
        RESULT_VARIABLE MANIFEST_RESULT
        ERROR_VARIABLE MANIFEST_ERROR
    )
    if(NOT MANIFEST_RESULT EQUAL 0)
        message(FATAL_ERROR "Cannot read ${MANIFEST}: ${MANIFEST_ERROR}")
    endif()

    # Re-read when the manifest changes, so a new dependency reconfigures.
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${MANIFEST}")

    include("${GENERATED}")
    foreach(VARIABLE
            PH_PLUGIN_ID PH_PLUGIN_NAME PH_PLUGIN_VERSION PH_PLUGIN_MODULE
            PH_PLUGIN_DESCRIPTION PH_PLUGIN_CATEGORY PH_PLUGIN_DEPENDS
            PH_PLUGIN_LINK_DEPENDS PH_PLUGIN_PLATFORMS
            PH_PLUGIN_PYTHON_REQUIREMENTS PH_PLUGIN_PYTHON_SITE_PACKAGES)
        set(${VARIABLE} "${${VARIABLE}}" PARENT_SCOPE)
    endforeach()
endfunction()

# Adds every plugin bundle under `pluginsDir`, dependencies first.
#
# Done in one pre-pass rather than by each plugin: the options have to exist
# before any of them is configured, or a plugin could not know whether the
# dependency it links is being built. Reading all the manifests up front is what
# makes that possible -- the same property that makes the runtime side work.
function(ph_add_plugin_directory PLUGINS_DIR)
    file(GLOB ENTRIES ${PLUGINS_DIR}/*)
    ph_platform_tag(PH_PLATFORM_TAG)

    set(PLUGIN_IDS "")
    foreach(ENTRY ${ENTRIES})
        if(NOT IS_DIRECTORY ${ENTRY} OR NOT EXISTS ${ENTRY}/plugin.toml)
            continue()
        endif()
        ph_read_plugin_manifest("${ENTRY}")
        # Not even an option where [build].platforms leaves this one out: a
        # project or a CI set can enable it everywhere and mean "where it can".
        if(NOT PH_PLATFORM_TAG IN_LIST PH_PLUGIN_PLATFORMS)
            message(STATUS "Phantom${PH_PLUGIN_ID} does not build on ${PH_PLATFORM_TAG}")
            continue()
        endif()
        list(APPEND PLUGIN_IDS "${PH_PLUGIN_ID}")
        set(DIR_${PH_PLUGIN_ID} "${ENTRY}")
        set(LINKS_${PH_PLUGIN_ID} "${PH_PLUGIN_LINK_DEPENDS}")
        set(ORDER_${PH_PLUGIN_ID} "${PH_PLUGIN_DEPENDS}")

        string(TOUPPER "${PH_PLUGIN_ID}" PLUGIN_UPPER)
        option(PH_ENABLE_${PLUGIN_UPPER} "Build the Phantom${PH_PLUGIN_ID} plugin" OFF)
    endforeach()

    # A linked dependency is not optional: enabling a consumer enables it. This
    # is what lets a support plugin like CPeriphery stay off until a board
    # plugin asks for it, without anyone maintaining that rule by hand.
    set(CHANGED TRUE)
    while(CHANGED)
        set(CHANGED FALSE)
        foreach(PLUGIN_ID ${PLUGIN_IDS})
            string(TOUPPER "${PLUGIN_ID}" PLUGIN_UPPER)
            if(NOT PH_ENABLE_${PLUGIN_UPPER})
                continue()
            endif()
            foreach(DEPENDENCY ${LINKS_${PLUGIN_ID}})
                if(NOT DEPENDENCY IN_LIST PLUGIN_IDS)
                    message(FATAL_ERROR "Phantom${PLUGIN_ID} links Phantom${DEPENDENCY}, "
                        "which does not build on ${PH_PLATFORM_TAG}: leave it out "
                        "of [build].platforms too")
                endif()
                string(TOUPPER "${DEPENDENCY}" DEPENDENCY_UPPER)
                if(NOT PH_ENABLE_${DEPENDENCY_UPPER})
                    message(STATUS
                        "Enabling Phantom${DEPENDENCY}: Phantom${PLUGIN_ID} links it")
                    set(PH_ENABLE_${DEPENDENCY_UPPER} ON CACHE BOOL
                        "Build the Phantom${DEPENDENCY} plugin" FORCE)
                    set(CHANGED TRUE)
                endif()
            endforeach()
        endforeach()
    endwhile()

    # Dependencies configured first, so their targets exist when a consumer
    # links them. Plain (non-link) dependencies order the build too, which keeps
    # this list the same one the runtime loads in.
    set(ORDERED "")
    set(REMAINING ${PLUGIN_IDS})
    list(LENGTH REMAINING PENDING)
    while(PENDING GREATER 0)
        set(PROGRESSED FALSE)
        foreach(PLUGIN_ID ${REMAINING})
            set(READY TRUE)
            foreach(DEPENDENCY ${LINKS_${PLUGIN_ID}} ${ORDER_${PLUGIN_ID}})
                if(DEPENDENCY IN_LIST REMAINING)
                    set(READY FALSE)
                endif()
            endforeach()
            if(READY)
                list(APPEND ORDERED "${PLUGIN_ID}")
                list(REMOVE_ITEM REMAINING "${PLUGIN_ID}")
                set(PROGRESSED TRUE)
            endif()
        endforeach()
        if(NOT PROGRESSED)
            message(FATAL_ERROR
                "Plugin dependencies form a cycle among: ${REMAINING}")
        endif()
        list(LENGTH REMAINING PENDING)
    endwhile()

    foreach(PLUGIN_ID ${ORDERED})
        add_subdirectory(${DIR_${PLUGIN_ID}})
    endforeach()
endfunction()

# Opens a plugin's CMakeLists: reads its manifest, declares its option, and
# leaves the directory immediately when it is disabled -- before
# ph_conan_install() or find_package() go looking for anything.
#
# A macro, not a function, so that return() ends the caller's CMakeLists.
macro(ph_plugin_begin)
    ph_read_plugin_manifest("${CMAKE_CURRENT_SOURCE_DIR}")
    if(NOT PH_PLUGIN_ID STREQUAL "${ARGV0}")
        message(FATAL_ERROR
            "ph_plugin_begin(${ARGV0}) does not match plugin.toml id "
            "'${PH_PLUGIN_ID}'")
    endif()

    ph_platform_tag(PH_PLATFORM_TAG)
    if(NOT PH_PLATFORM_TAG IN_LIST PH_PLUGIN_PLATFORMS)
        return()
    endif()

    string(TOUPPER "${PH_PLUGIN_ID}" PH_PLUGIN_UPPER)
    option(PH_ENABLE_${PH_PLUGIN_UPPER} "Build the Phantom${PH_PLUGIN_ID} plugin" OFF)

    if(NOT PH_ENABLE_${PH_PLUGIN_UPPER})
        message(STATUS "Phantom${PH_PLUGIN_ID} disabled "
                       "(set PH_ENABLE_${PH_PLUGIN_UPPER}=ON to build)")
        return()
    endif()

    # A linked dependency is part of this plugin's image; without it there is
    # nothing to build.
    foreach(PH_DEPENDENCY ${PH_PLUGIN_LINK_DEPENDS})
        string(TOUPPER "${PH_DEPENDENCY}" PH_DEPENDENCY_UPPER)
        if(NOT PH_ENABLE_${PH_DEPENDENCY_UPPER})
            message(FATAL_ERROR
                "Phantom${PH_PLUGIN_ID} links ${PH_DEPENDENCY}; enable "
                "PH_ENABLE_${PH_DEPENDENCY_UPPER} too")
        endif()
    endforeach()

    cmake_language(DEFER CALL ph_pch_mark_mismatches)
endmacro()

# The packages a lock file names (pinned, with hashes), from PyPI into
# DESTINATION, for scripts to import: installed by PhantomPython's interpreter,
# so the wheels are the ones the Python the bundle runs with takes. Wheels
# only, each checked against its hash; installed again when the file changes.
function(ph_python_packages TARGET_NAME REQUIREMENTS DESTINATION)
    get_property(PYTHON GLOBAL PROPERTY PH_PYTHON_INSTALLER)
    if(NOT PYTHON)
        message(FATAL_ERROR "${TARGET_NAME} carries Python packages, which "
            "PhantomPython's interpreter installs: enable PH_ENABLE_PYTHON")
    endif()
    set(STAMP "${CMAKE_CURRENT_BINARY_DIR}/${TARGET_NAME}-python-packages.stamp")
    add_custom_command(OUTPUT "${STAMP}"
        COMMAND ${CMAKE_COMMAND} -E rm -rf "${DESTINATION}"
        COMMAND "${PYTHON}" -I -m pip install --disable-pip-version-check
            --no-input --no-deps --only-binary=:all: --require-hashes
            --target "${DESTINATION}" -r "${REQUIREMENTS}"
        # Console scripts, which name the interpreter that installed them.
        COMMAND ${CMAKE_COMMAND} -E rm -rf "${DESTINATION}/bin"
        COMMAND ${CMAKE_COMMAND} -E touch "${STAMP}"
        DEPENDS "${REQUIREMENTS}"
        COMMENT "Installing the Python packages of ${TARGET_NAME}"
        VERBATIM)
    add_custom_target(${TARGET_NAME}PythonPackages DEPENDS "${STAMP}")
    add_dependencies(${TARGET_NAME} ${TARGET_NAME}PythonPackages)
endfunction()

function(ph_add_plugin PLUGIN_ID)
    cmake_parse_arguments(ARG "NO_VENDOR_DEPS;NO_TESTS" ""
                          "SOURCES;LINK;INCLUDE;PAYLOADS;RUNTIME_DIRS;RUNTIME_FILES;PRELOADS;LICENSES" ${ARGN})

    if(NOT PH_PLUGIN_ID STREQUAL PLUGIN_ID)
        message(FATAL_ERROR
            "ph_add_plugin(${PLUGIN_ID}) without a matching "
            "ph_plugin_begin(${PLUGIN_ID})")
    endif()

    set(TARGET_NAME "Phantom${PLUGIN_ID}")

    if(NOT ARG_SOURCES)
        file(GLOB ARG_SOURCES CONFIGURE_DEPENDS
             ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
    endif()
    file(GLOB PLUGIN_HEADERS CONFIGURE_DEPENDS
         ${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp)
    source_group("" FILES ${ARG_SOURCES} ${PLUGIN_HEADERS})

    add_library(${TARGET_NAME} SHARED ${ARG_SOURCES} ${PLUGIN_HEADERS})
    ph_link_time_optimize(${TARGET_NAME})
    target_include_directories(${TARGET_NAME}
        PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
    if(ARG_INCLUDE)
        target_include_directories(${TARGET_NAME} PRIVATE ${ARG_INCLUDE})
    endif()

    target_link_libraries(${TARGET_NAME} PRIVATE PhEngine ${ARG_LINK})
    # A name nobody defines fails here, as on the other platforms, and not as a
    # plugin that does not load -- whose tests then skip themselves.
    if(UNIX AND NOT APPLE AND NOT PH_SANITIZE)
        target_link_options(${TARGET_NAME} PRIVATE "LINKER:-z,defs")
    endif()
    foreach(DEPENDENCY ${PH_PLUGIN_LINK_DEPENDS})
        target_link_libraries(${TARGET_NAME} PRIVATE Phantom${DEPENDENCY})
    endforeach()
    foreach(DEPENDENCY ${PH_PLUGIN_DEPENDS})
        if(TARGET Phantom${DEPENDENCY})
            add_dependencies(${TARGET_NAME} Phantom${DEPENDENCY})
        endif()
    endforeach()

    ph_platform_tag(PLATFORM_TAG)
    set(BUNDLE_DIR "${PH_PLUGIN_DIR}/${PLUGIN_ID}")
    set(BUNDLE_BIN_DIR "${BUNDLE_DIR}/bin/${PLATFORM_TAG}")

    set_target_properties(${TARGET_NAME} PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY "${BUNDLE_BIN_DIR}"
        RUNTIME_OUTPUT_DIRECTORY "${BUNDLE_BIN_DIR}"
        PDB_OUTPUT_DIRECTORY "${BUNDLE_BIN_DIR}"
    )

    # $ORIGIN reaches the vendored dependencies beside the module; four levels
    # up is <bin>, where libPhEngine lives; a linked sibling is found through
    # its own bundle. Appended to the build rpath rather than replacing it, so
    # a developer build still resolves conan's libraries from their cache.
    if(NOT WIN32)
        if(APPLE)
            set(ORIGIN "@loader_path")
        else()
            set(ORIGIN "$ORIGIN")
        endif()
        set(PLUGIN_RPATH "${ORIGIN}" "${ORIGIN}/../../../..")
        # In an application bundle the plugins are under Resources and the
        # engine is not beside them: one more level up, and across.
        if(APPLE)
            list(APPEND PLUGIN_RPATH "${ORIGIN}/../../../../../Frameworks")
        endif()
        foreach(DEPENDENCY ${PH_PLUGIN_LINK_DEPENDS})
            list(APPEND PLUGIN_RPATH
                 "${ORIGIN}/../../../${DEPENDENCY}/bin/${PLATFORM_TAG}")
        endforeach()
        set_property(TARGET ${TARGET_NAME} APPEND
                     PROPERTY BUILD_RPATH ${PLUGIN_RPATH})
        set_property(TARGET ${TARGET_NAME} APPEND
                     PROPERTY INSTALL_RPATH ${PLUGIN_RPATH})
    endif()

    set(VENDOR_DEPS ON)
    if(ARG_NO_VENDOR_DEPS)
        set(VENDOR_DEPS OFF)
    endif()

    # Anything the plugin ships beside its code. Only the directories that exist
    # are copied, so a plugin without assets needs to say nothing.
    set(PAYLOAD_DIRS "")
    foreach(PAYLOAD assets licenses resources python ${ARG_PAYLOADS})
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${PAYLOAD}")
            list(APPEND PAYLOAD_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/${PAYLOAD}")
        endif()
    endforeach()
    # ⚠️ The lists go to the bundling step in a file, not on its command line.
    # Ninja on Windows runs the link and this step as one
    # `cmd /C "... && cmd /C "...""`, where the nested quotes leave a quoted
    # argument unquoted to the outer cmd: a |-joined list was split into a pipe
    # there (RFID's 36 backends: "'C:' is not recognized"), and that many paths
    # also run toward cmd's 8191-character limit.
    # The graph of the plugin's own conan install, whose packages its bundle
    # credits. Found by where the install puts it rather than through a
    # variable, which a plugin without a conanfile would inherit from the
    # directory above.
    set(CONAN_GRAPH "")
    if(PH_USE_CONAN AND (EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/conanfile.py" OR
                         EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/conanfile.txt"))
        ph_conan_output_dir("${CMAKE_CURRENT_SOURCE_DIR}" CONAN_OUTPUT_DIR CONAN_BUNDLE)
        if(EXISTS "${CONAN_OUTPUT_DIR}/graph.json")
            set(CONAN_GRAPH "${CONAN_OUTPUT_DIR}/graph.json")
            # A new graph is a new list of licences: bundled again even when
            # the module would not relink.
            set_property(TARGET ${TARGET_NAME} APPEND PROPERTY
                LINK_DEPENDS "${CONAN_GRAPH}")
        endif()
    endif()
    set(LICENSE_COLLECTOR "${CMAKE_SOURCE_DIR}/tools/licenses/collect.py")
    set_property(TARGET ${TARGET_NAME} APPEND PROPERTY
        LINK_DEPENDS "${LICENSE_COLLECTOR}")

    set(BUNDLE_LISTS "${CMAKE_CURRENT_BINARY_DIR}/${TARGET_NAME}-bundle-lists.cmake")
    file(CONFIGURE OUTPUT "${BUNDLE_LISTS}" CONTENT
"set(PAYLOAD_DIRS [==[@PAYLOAD_DIRS@]==])
set(RUNTIME_DIRS [==[@ARG_RUNTIME_DIRS@]==])
set(RUNTIME_FILES [==[@ARG_RUNTIME_FILES@]==])
set(PRELOADS [==[@ARG_PRELOADS@]==])
set(LICENSES [==[@ARG_LICENSES@]==])
set(CONAN_GRAPH [==[@CONAN_GRAPH@]==])
set(PYTHON [==[@Python3_EXECUTABLE@]==])
set(LICENSE_COLLECTOR [==[@LICENSE_COLLECTOR@]==])
" @ONLY)

    add_custom_command(TARGET ${TARGET_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND}
            -DSOURCE_MANIFEST=${CMAKE_CURRENT_SOURCE_DIR}/plugin.toml
            -DBUNDLE_DIR=${BUNDLE_DIR}
            -DMODULE_FILE=$<TARGET_FILE:${TARGET_NAME}>
            -DPLATFORM_TAG=${PLATFORM_TAG}
            -DVENDOR_DEPS=${VENDOR_DEPS}
            -DBUNDLE_LISTS=${BUNDLE_LISTS}
            -DCMAKE_OBJDUMP=${CMAKE_OBJDUMP}
            -P "${CMAKE_SOURCE_DIR}/cmake/PhPluginBundle.cmake"
        COMMENT "Bundling ${PLUGIN_ID}"
        VERBATIM
    )

    if(PH_PLUGIN_PYTHON_REQUIREMENTS)
        ph_python_packages(${TARGET_NAME} "${PH_PLUGIN_PYTHON_REQUIREMENTS}"
            "${BUNDLE_DIR}/${PH_PLUGIN_PYTHON_SITE_PACKAGES}")
    endif()

    # The bundle installs as the directory that step assembled: the layout that
    # runs from <plugins>/<Id>/ is the layout that ships. Debugger files are
    # the one thing in it that belongs to the build rather than to the bundle.
    # A component of its own: the application's package carries no plugin, and
    # each ships as a .phplugin (cmake/PhPackage.cmake). With the permissions it
    # has: a program a bundle runs has to stay one.
    install(DIRECTORY "${BUNDLE_DIR}"
        DESTINATION "${PH_INSTALL_DIR}/plugins"
        COMPONENT Plugin${PLUGIN_ID}
        USE_SOURCE_PERMISSIONS
        PATTERN "*.pdb" EXCLUDE
        PATTERN "*.ilk" EXCLUDE
    )
    ph_install_strip("${PH_INSTALL_DIR}/plugins/${PLUGIN_ID}"
        COMPONENT Plugin${PLUGIN_ID})

    # Recorded for package_plugins: one .phplugin per plugin this tree builds.
    set_property(GLOBAL APPEND PROPERTY PH_ENABLED_PLUGINS "${PLUGIN_ID}")

    if(PH_ENABLE_TESTING AND NOT ARG_NO_TESTS
       AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/test/CMakeLists.txt)
        add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/test)
        # The engine's lint sees only the engine's types; this one runs where
        # the plugin's are registered.
        if(TARGET ${PROJECT_NAME}Test)
            target_sources(${PROJECT_NAME}Test PRIVATE
                "${CMAKE_SOURCE_DIR}/engine/test/reflection/PhPluginApiLintTest.cpp"
                "${CMAKE_SOURCE_DIR}/engine/test/reflection/PhApiSnapshot.cpp")
        endif()
    endif()
endfunction()
