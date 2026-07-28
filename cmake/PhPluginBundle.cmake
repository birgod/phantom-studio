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

cmake_minimum_required(VERSION 3.16)

get_filename_component(MODULE_NAME "${MODULE_FILE}" NAME)
set(BIN_DIR "${BUNDLE_DIR}/bin/${PLATFORM_TAG}")
file(MAKE_DIRECTORY "${BIN_DIR}")

set(PRELOAD_ENTRIES "")
set(LICENSE_ENTRIES "")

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
    file(GET_RUNTIME_DEPENDENCIES
        LIBRARIES "${MODULE_FILE}"
        RESOLVED_DEPENDENCIES_VAR RESOLVED
        UNRESOLVED_DEPENDENCIES_VAR UNRESOLVED
        PRE_EXCLUDE_REGEXES
            "api-ms-.*" "ext-ms-.*"
            "^(libc|libm|libdl|librt|libpthread|libgcc_s|libstdc\\+\\+|ld-linux.*)\\.so.*"
            "^(kernel32|user32|advapi32|msvcrt|ucrtbase|vcruntime.*|ws2_32|shell32|ole32|oleaut32|gdi32|bcrypt|crypt32|secur32|dbghelp|setupapi|winmm|imm32|version)\\.dll$"
        POST_EXCLUDE_REGEXES
            "^/lib" "^/lib64" "^/usr/lib" "^/usr/lib64"
            "^/System/Library" "^/usr/local/lib/lib(System|c\\+\\+)"
            "[Ss]ystem32"
            "libPhEngine" "libPhantom" "Phantom[A-Za-z]*\\.dll$"
    )

    foreach(DEPENDENCY ${RESOLVED})
        get_filename_component(DEPENDENCY_NAME "${DEPENDENCY}" NAME)
        file(COPY "${DEPENDENCY}" DESTINATION "${BIN_DIR}" FOLLOW_SYMLINK_CHAIN)
        list(APPEND PRELOAD_ENTRIES "  \"bin/${PLATFORM_TAG}/${DEPENDENCY_NAME}\",")

        # Ship the library's licence with the library. A conan package keeps it
        # in <package>/licenses, a few levels above the .so, so walk up looking
        # for one. Copying the binary without its licence is the kind of thing
        # that is nobody's job until it is a problem.
        get_filename_component(SEARCH_DIR "${DEPENDENCY}" DIRECTORY)
        set(LICENSE_DIR "")
        foreach(LEVEL RANGE 3)
            if(EXISTS "${SEARCH_DIR}/licenses")
                set(LICENSE_DIR "${SEARCH_DIR}/licenses")
                break()
            endif()
            get_filename_component(SEARCH_DIR "${SEARCH_DIR}" DIRECTORY)
        endforeach()
        if(NOT LICENSE_DIR)
            continue()
        endif()

        # "libmujoco.so.3.7.0" -> "mujoco": the file name is the only name we
        # actually have (a conan package directory is a hash).
        string(REGEX REPLACE "^lib" "" LIBRARY_NAME "${DEPENDENCY_NAME}")
        string(REGEX REPLACE "\\.(so|dylib|dll).*$" "" LIBRARY_NAME "${LIBRARY_NAME}")

        file(GLOB LICENSE_FILES "${LICENSE_DIR}/*")
        foreach(LICENSE_FILE ${LICENSE_FILES})
            if(IS_DIRECTORY "${LICENSE_FILE}")
                continue()
            endif()
            get_filename_component(LICENSE_NAME "${LICENSE_FILE}" NAME)
            file(COPY "${LICENSE_FILE}"
                 DESTINATION "${BUNDLE_DIR}/licenses/third_party/${LIBRARY_NAME}")
            # No spdx: the file is here to be read, and guessing an identifier
            # from it would be worse than leaving it out.
            list(APPEND LICENSE_ENTRIES
                "\n[[license]]\nname = \"${LIBRARY_NAME}\"\nfile = \"licenses/third_party/${LIBRARY_NAME}/${LICENSE_NAME}\"\n")
        endforeach()
    endforeach()

    if(UNRESOLVED)
        # Not fatal: on Linux most of these are the system libraries excluded
        # above being reported by name. Worth seeing when a bundle misbehaves.
        message(STATUS "${MODULE_NAME}: unresolved at bundle time: ${UNRESOLVED}")
    endif()
endif()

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

# The licences of what got vendored, appended after the hand-written ones so
# the manifest lists everything the bundle actually ships.
string(JOIN "" LICENSE_TEXT ${LICENSE_ENTRIES})

file(WRITE "${BUNDLE_DIR}/plugin.toml"
     "${MANIFEST_TEXT}${LIBRARY_TABLE}${LICENSE_TEXT}")
