# Assembles a plugin bundle. Run with `cmake -P` as a POST_BUILD step, because
# everything here needs the built module to exist: the vendored dependencies are
# read out of it, and the staged manifest names both.
#
# Expected -D variables:
#   SOURCE_MANIFEST  the plugin's hand-written plugin.toml
#   BUNDLE_DIR       <plugins>/<Id>
#   MODULE_FILE      the built shared object
#   PLATFORM_TAG     linux-x64, windows-x64, ...
#   VENDOR_DEPS      ON/OFF
#   BUNDLE_LISTS     a file ph_add_plugin wrote at configure time, which sets:
#     PAYLOAD_DIRS   ;-list of source directories copied verbatim (assets, ...)
#     RUNTIME_DIRS   ;-list of directories the vendored libraries are looked for
#                    in, beyond the module's own rpath
#     RUNTIME_FILES  ;-list of libraries copied beside the module that it opens
#                    itself rather than links (not preloaded)
#     PRELOADS       ;-list of libraries, relative to the bundle (or absolute),
#                    preloaded ahead of the vendored ones; not copied
#     LICENSES       ;-list of <name>=<file or folder>: licences the plugin
#                    names, of what the build cannot see (an SDK's)
#     CONAN_GRAPH    the graph the plugin's conan install resolved, or empty
#     PYTHON         the interpreter that runs LICENSE_COLLECTOR
#     LICENSE_COLLECTOR  tools/licenses/collect.py
#   (Lists on the command line do not survive Ninja's nested cmd /C on
#   Windows: see ph_add_plugin.)

cmake_minimum_required(VERSION 3.27)
# file(GET_RUNTIME_DEPENDENCIES) below matches its filters against paths with
# forward slashes only (CMake 4.3). Unset, CMake warned once a plugin on Windows.
# The filters take either separator, so it changes nothing they match.
if(POLICY CMP0207)
    cmake_policy(SET CMP0207 NEW)
endif()

include("${BUNDLE_LISTS}")

get_filename_component(MODULE_NAME "${MODULE_FILE}" NAME)
set(BIN_DIR "${BUNDLE_DIR}/bin/${PLATFORM_TAG}")
file(MAKE_DIRECTORY "${BIN_DIR}")

# The licences the bundle carries, beyond what the conan graph credits:
# <name>=<file or folder>, for tools/licenses/collect.py.
set(LICENSE_EXTRAS ${LICENSES})

function(ph_bundle_licence LIBRARY)
    # Ship the library's licence with the library, so a .phplugin handed to
    # someone else is complete on its own. Found in a licenses/ folder above
    # it, where a conan package and some SDKs keep theirs. One from a package
    # the graph credits is listed once, by the package's name.
    get_filename_component(SEARCH_DIR "${LIBRARY}" DIRECTORY)
    set(LICENSE_ROOT "")
    foreach(LEVEL RANGE 3)
        if(EXISTS "${SEARCH_DIR}/licenses")
            set(LICENSE_ROOT "${SEARCH_DIR}")
            break()
        endif()
        get_filename_component(SEARCH_DIR "${SEARCH_DIR}" DIRECTORY)
    endforeach()
    if(NOT LICENSE_ROOT)
        return()
    endif()

    # "libmujoco.so.3.7.0" -> "mujoco": the file name is the only name we
    # have for what no graph lists (a conan package directory is a hash).
    get_filename_component(LIBRARY_FILE_NAME "${LIBRARY}" NAME)
    string(REGEX REPLACE "^lib" "" LIBRARY_NAME "${LIBRARY_FILE_NAME}")
    string(REGEX REPLACE "\\.(so|dylib|dll).*$" "" LIBRARY_NAME "${LIBRARY_NAME}")

    list(APPEND LICENSE_EXTRAS "${LIBRARY_NAME}=${LICENSE_ROOT}")
    set(LICENSE_EXTRAS "${LICENSE_EXTRAS}" PARENT_SCOPE)
endfunction()

# macOS: a vendored library names its own dependencies by @rpath and keeps the
# run paths of the machine that built it, so preloaded on its own -- before
# the module whose @loader_path would answer for it -- it finds none of the
# libraries beside it. It is given the folder it sits in, and signed again:
# the edit voids the linker's signature, and arm64 runs nothing unsigned.
function(ph_bundle_rpath LIBRARY)
    if(NOT CMAKE_HOST_APPLE)
        return()
    endif()
    file(REAL_PATH "${LIBRARY}" LIBRARY)
    execute_process(COMMAND otool -l "${LIBRARY}"
        OUTPUT_VARIABLE LOAD_COMMANDS RESULT_VARIABLE RESULT)
    if(NOT RESULT EQUAL 0 OR NOT LOAD_COMMANDS MATCHES "LC_ID_DYLIB")
        return()
    endif()
    if(LOAD_COMMANDS MATCHES "path @loader_path \\(offset")
        return()
    endif()
    # A vendor's signature would be broken by the edit anyway (and
    # install_name_tool warns that it is); the ad-hoc one below replaces it.
    execute_process(COMMAND codesign --remove-signature "${LIBRARY}"
        OUTPUT_QUIET ERROR_QUIET)
    execute_process(
        COMMAND install_name_tool -add_rpath @loader_path "${LIBRARY}"
        COMMAND_ERROR_IS_FATAL ANY)
    execute_process(
        COMMAND codesign --force --sign - "${LIBRARY}"
        OUTPUT_QUIET ERROR_QUIET COMMAND_ERROR_IS_FATAL ANY)
endfunction()

# Whether the module finds a vendored library without help. On macOS it does
# where it names the library by @rpath: its run path starts with the folder both
# are in. Preloading such a library does harm there: dyld shows what was opened
# on its own to nobody else, and a module that shares templates with it
# (OpenUSD's singletons) is refused, "Expected as weak-def export from some
# loaded dylib". One named by an absolute path is not on another machine, and is
# still preloaded.
function(ph_bundle_finds_itself LIBRARY OUTPUT_VARIABLE)
    set(${OUTPUT_VARIABLE} OFF PARENT_SCOPE)
    if(NOT CMAKE_HOST_APPLE)
        return()
    endif()
    execute_process(COMMAND otool -D "${LIBRARY}"
        OUTPUT_VARIABLE INSTALL_NAME RESULT_VARIABLE RESULT)
    if(RESULT EQUAL 0 AND INSTALL_NAME MATCHES "\n@rpath/")
        set(${OUTPUT_VARIABLE} ON PARENT_SCOPE)
    endif()
endfunction()

set(PRELOAD_ENTRIES "")

# Named by the plugin, so first: what is vendored may need them.
foreach(PRELOAD ${PRELOADS})
    list(APPEND PRELOAD_ENTRIES "  \"${PRELOAD}\",")
endforeach()

if(VENDOR_DEPS)
    # Last build's vendored copies go first. The module's rpath starts with
    # $ORIGIN, so leaving them here would have the resolver find them instead of
    # the packages they came from -- the dependency still resolves, but its
    # licence no longer sits above it and would silently drop out of the
    # bundle on every build after the first.
    # Compared by name: BIN_DIR is built from PH_PLUGIN_DIR, which carries a
    # generator expression, so the two spellings of the same path are not
    # textually equal and the module itself would be the first thing deleted.
    file(GLOB PREVIOUS_VENDORED "${BIN_DIR}/*")
    foreach(STALE ${PREVIOUS_VENDORED})
        get_filename_component(STALE_NAME "${STALE}" NAME)
        if(NOT STALE_NAME STREQUAL "${MODULE_NAME}")
            file(REMOVE "${STALE}")
        endif()
    endforeach()

    # Third-party libraries the plugin needs, copied in so the bundle can be
    # moved to another machine. System libraries are excluded (they are the
    # host's job), and so is anything of ours: PhEngine is the process that
    # loads us, and a sibling plugin is reached through its own bundle.

    # Windows looks in its own folders before ours, so a library the system
    # ships under the same name resolves there: since 24H2, Windows ML puts an
    # onnxruntime.dll (1.17) in System32. Left out as a system library, the
    # plugin would load that one instead of the one it was built against. The
    # package's own libraries are kept whichever folder they resolved in, and
    # copied from the package below.
    set(OWN_REGEXES "")
    if(CMAKE_HOST_WIN32)
        foreach(DIR ${RUNTIME_DIRS})
            file(GLOB OWN_LIBRARIES "${DIR}/*.dll")
            foreach(OWN_LIBRARY ${OWN_LIBRARIES})
                get_filename_component(OWN_NAME "${OWN_LIBRARY}" NAME)
                string(REPLACE "." "\\." OWN_NAME "${OWN_NAME}")
                list(APPEND OWN_REGEXES "[Ss]ystem32[/\\\\]${OWN_NAME}$")
            endforeach()
        endforeach()
    endif()

    # ALSA is the host's too, wherever it was linked from: it reads its
    # configuration from a path set as it was built, so a copy of a package's
    # finds none on another machine.
    file(GET_RUNTIME_DEPENDENCIES
        LIBRARIES "${MODULE_FILE}"
        DIRECTORIES ${RUNTIME_DIRS}
        RESOLVED_DEPENDENCIES_VAR RESOLVED
        UNRESOLVED_DEPENDENCIES_VAR UNRESOLVED
        PRE_EXCLUDE_REGEXES
            "api-ms-.*" "ext-ms-.*"
            "^(libc|libm|libdl|librt|libpthread|libgcc_s|libstdc\\+\\+|ld-linux.*)\\.so.*"
            "^(kernel32|user32|advapi32|msvcrt|ucrtbase|vcruntime.*|ws2_32|shell32|ole32|oleaut32|gdi32|bcrypt|crypt32|secur32|dbghelp|setupapi|winmm|imm32|version)\\.dll$"
        POST_INCLUDE_REGEXES ${OWN_REGEXES}
        POST_EXCLUDE_REGEXES
            "^/lib" "^/lib64" "^/usr/lib" "^/usr/lib64"
            "^/System/Library" "^/usr/local/lib/lib(System|c\\+\\+)"
            "[Ss]ystem32"
            "/libasound\\.so"
            "libPhEngine" "libPhantom" "Phantom[A-Za-z]*\\.dll$"
    )

    foreach(DEPENDENCY ${RESOLVED})
        get_filename_component(DEPENDENCY_NAME "${DEPENDENCY}" NAME)
        if(DEPENDENCY MATCHES "[Ss]ystem32")
            foreach(DIR ${RUNTIME_DIRS})
                if(EXISTS "${DIR}/${DEPENDENCY_NAME}")
                    set(DEPENDENCY "${DIR}/${DEPENDENCY_NAME}")
                    break()
                endif()
            endforeach()
        endif()
        file(COPY "${DEPENDENCY}" DESTINATION "${BIN_DIR}" FOLLOW_SYMLINK_CHAIN)
        ph_bundle_rpath("${BIN_DIR}/${DEPENDENCY_NAME}")
        ph_bundle_finds_itself("${BIN_DIR}/${DEPENDENCY_NAME}" FINDS_ITSELF)
        if(NOT FINDS_ITSELF)
            list(APPEND PRELOAD_ENTRIES "  \"bin/${PLATFORM_TAG}/${DEPENDENCY_NAME}\",")
        endif()

        ph_bundle_licence("${DEPENDENCY}")
    endforeach()

    if(UNRESOLVED)
        # Not fatal: on Linux most of these are the system libraries excluded
        # above being reported by name. Worth seeing when a bundle misbehaves.
        message(STATUS "${MODULE_NAME}: unresolved at bundle time: ${UNRESOLVED}")
    endif()
endif()

# Asked for by name, so copied whether or not the rest is vendored.
foreach(RUNTIME_FILE ${RUNTIME_FILES})
    file(COPY "${RUNTIME_FILE}" DESTINATION "${BIN_DIR}" FOLLOW_SYMLINK_CHAIN)
    ph_bundle_licence("${RUNTIME_FILE}")
endforeach()

# The licences of what the bundle carries, into it: the texts under
# licenses/third_party/, and the [[license]] tables that name them appended to
# the staged manifest below, which is what the editor lists. A .phplugin is
# handed out on its own, so it credits all it carries itself.
set(LICENSE_TABLES "")
if(PYTHON AND LICENSE_COLLECTOR)
    set(COLLECT_ARGUMENTS --manifest "${SOURCE_MANIFEST}")
    if(CONAN_GRAPH AND EXISTS "${CONAN_GRAPH}")
        list(APPEND COLLECT_ARGUMENTS --graph "${CONAN_GRAPH}")
    endif()
    foreach(EXTRA ${LICENSE_EXTRAS})
        list(APPEND COLLECT_ARGUMENTS --extra "${EXTRA}")
    endforeach()
    execute_process(
        COMMAND "${PYTHON}" "${LICENSE_COLLECTOR}" plugin "${BUNDLE_DIR}"
                ${COLLECT_ARGUMENTS}
        OUTPUT_VARIABLE LICENSE_TABLES
        RESULT_VARIABLE COLLECT_RESULT
    )
    if(NOT COLLECT_RESULT EQUAL 0)
        message(FATAL_ERROR "${MODULE_NAME}: collecting the licences failed")
    endif()
else()
    message(WARNING "${MODULE_NAME}: no Python to collect the licences with -- "
                    "the bundle credits none")
endif()

foreach(PAYLOAD ${PAYLOAD_DIRS})
    if(EXISTS "${PAYLOAD}")
        file(COPY "${PAYLOAD}" DESTINATION "${BUNDLE_DIR}")
    endif()
endforeach()

# The staged manifest is the hand-written one plus what only the build knows:
# which file this platform's binary actually is, what got vendored next to it,
# and the licences of all it carries. Keeping [[library]] and the derived
# [[license]] out of the source manifest is what stops the two from ever
# disagreeing.
file(READ "${SOURCE_MANIFEST}" MANIFEST_TEXT)

set(LIBRARY_TABLE "\n[[library]]\nplatform = \"${PLATFORM_TAG}\"\nmodule = \"bin/${PLATFORM_TAG}/${MODULE_NAME}\"\n")
if(PRELOAD_ENTRIES)
    list(JOIN PRELOAD_ENTRIES "\n" PRELOAD_TEXT)
    string(APPEND LIBRARY_TABLE "preload = [\n${PRELOAD_TEXT}\n]\n")
endif()
if(LICENSE_TABLES)
    string(APPEND LIBRARY_TABLE "\n# Derived by tools/licenses/collect.py.\n${LICENSE_TABLES}")
endif()

file(WRITE "${BUNDLE_DIR}/plugin.toml" "${MANIFEST_TEXT}${LIBRARY_TABLE}")
