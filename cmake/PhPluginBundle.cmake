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
#   PAYLOAD_DIRS     ;-list of source directories copied verbatim (assets, ...)
#   RUNTIME_DIRS     ;-list of directories the vendored libraries are looked for
#                    in, beyond the module's own rpath
#   RUNTIME_FILES    ;-list of libraries copied beside the module that it opens
#                    itself rather than links (not preloaded)
#   PRELOADS         ;-list of libraries, relative to the bundle (or absolute),
#                    preloaded ahead of the vendored ones; not copied

cmake_minimum_required(VERSION 3.27)

get_filename_component(MODULE_NAME "${MODULE_FILE}" NAME)
set(BIN_DIR "${BUNDLE_DIR}/bin/${PLATFORM_TAG}")
file(MAKE_DIRECTORY "${BIN_DIR}")

function(ph_bundle_licence LIBRARY)
    # Ship the library's licence with the library, so a .phplugin handed to
    # someone else is complete on its own. It is not added to the manifest:
    # tools/licenses/collect.py already credits this plugin's dependencies
    # from its conanfile, and two sources would list each one twice.
    get_filename_component(SEARCH_DIR "${LIBRARY}" DIRECTORY)
    set(LICENSE_DIR "")
    foreach(LEVEL RANGE 3)
        if(EXISTS "${SEARCH_DIR}/licenses")
            set(LICENSE_DIR "${SEARCH_DIR}/licenses")
            break()
        endif()
        get_filename_component(SEARCH_DIR "${SEARCH_DIR}" DIRECTORY)
    endforeach()
    if(NOT LICENSE_DIR)
        return()
    endif()

    # "libmujoco.so.3.7.0" -> "mujoco": the file name is the only name we
    # actually have (a conan package directory is a hash).
    get_filename_component(LIBRARY_FILE_NAME "${LIBRARY}" NAME)
    string(REGEX REPLACE "^lib" "" LIBRARY_NAME "${LIBRARY_FILE_NAME}")
    string(REGEX REPLACE "\\.(so|dylib|dll).*$" "" LIBRARY_NAME "${LIBRARY_NAME}")

    file(GLOB LICENSE_FILES "${LICENSE_DIR}/*")
    foreach(LICENSE_FILE ${LICENSE_FILES})
        if(IS_DIRECTORY "${LICENSE_FILE}")
            continue()
        endif()
        file(COPY "${LICENSE_FILE}"
             DESTINATION "${BUNDLE_DIR}/licenses/third_party/${LIBRARY_NAME}")
    endforeach()
endfunction()

set(PRELOAD_ENTRIES "")

# Named by the plugin, so first: what is vendored may need them.
string(REPLACE "|" ";" PRELOADS "${PRELOADS}")
foreach(PRELOAD ${PRELOADS})
    list(APPEND PRELOAD_ENTRIES "  \"${PRELOAD}\",")
endforeach()

if(VENDOR_DEPS)
    # Last build's vendored copies go first. The module's rpath starts with
    # $ORIGIN, so leaving them here would have the resolver find them instead of
    # the packages they came from -- the dependency still resolves, but its
    # licence no longer sits above it and would silently drop out of the
    # manifest on every build after the first.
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
    string(REPLACE "|" ";" RUNTIME_DIRS "${RUNTIME_DIRS}")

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
        list(APPEND PRELOAD_ENTRIES "  \"bin/${PLATFORM_TAG}/${DEPENDENCY_NAME}\",")

        ph_bundle_licence("${DEPENDENCY}")
    endforeach()

    if(UNRESOLVED)
        # Not fatal: on Linux most of these are the system libraries excluded
        # above being reported by name. Worth seeing when a bundle misbehaves.
        message(STATUS "${MODULE_NAME}: unresolved at bundle time: ${UNRESOLVED}")
    endif()
endif()

# Asked for by name, so copied whether or not the rest is vendored.
string(REPLACE "|" ";" RUNTIME_FILES "${RUNTIME_FILES}")
foreach(RUNTIME_FILE ${RUNTIME_FILES})
    file(COPY "${RUNTIME_FILE}" DESTINATION "${BIN_DIR}" FOLLOW_SYMLINK_CHAIN)
    ph_bundle_licence("${RUNTIME_FILE}")
endforeach()

# Passed as a |-separated list: a ;-list would be split by the -D argument.
string(REPLACE "|" ";" PAYLOAD_DIRS "${PAYLOAD_DIRS}")
foreach(PAYLOAD ${PAYLOAD_DIRS})
    if(EXISTS "${PAYLOAD}")
        file(COPY "${PAYLOAD}" DESTINATION "${BUNDLE_DIR}")
    endif()
endforeach()

# The staged manifest is the hand-written one plus what only the build knows:
# which file this platform's binary actually is, and what got vendored next to
# it. Keeping [[library]] out of the source manifest is what stops the two from
# ever disagreeing.
file(READ "${SOURCE_MANIFEST}" MANIFEST_TEXT)

set(LIBRARY_TABLE "\n[[library]]\nplatform = \"${PLATFORM_TAG}\"\nmodule = \"bin/${PLATFORM_TAG}/${MODULE_NAME}\"\n")
if(PRELOAD_ENTRIES)
    list(JOIN PRELOAD_ENTRIES "\n" PRELOAD_TEXT)
    string(APPEND LIBRARY_TABLE "preload = [\n${PRELOAD_TEXT}\n]\n")
endif()

file(WRITE "${BUNDLE_DIR}/plugin.toml" "${MANIFEST_TEXT}${LIBRARY_TABLE}")
