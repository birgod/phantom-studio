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

if(VENDOR_DEPS)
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

file(WRITE "${BUNDLE_DIR}/plugin.toml" "${MANIFEST_TEXT}${LIBRARY_TABLE}")
