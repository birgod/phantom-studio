# Where an installed build puts things.
#
# The application is laid out as bin/ is in a build tree: exe:// is the
# executable's own directory, and shaders, plugins and licences are all looked
# up through it. On Windows that directory is the install prefix. On Linux it
# sits inside a prefix shaped like /usr, which is what a .deb unpacks into:
#
#   bin/PhantomStudio       a link to the executable, for PATH
#   lib/phantomstudio/      the application
#   share/                  the desktop entry and its icons
#
# The link costs nothing: the executable finds itself through /proc/self/exe,
# which names the file and not the link it was started by.
#
# On macOS it is an application bundle, which has a place for each kind of
# thing, and a signature that only holds when each is in its own:
#
#   Phantom Studio.app/Contents/
#     MacOS/                the executable
#     Frameworks/           our libraries, and Qt once it is deployed
#     Resources/            exe://
#
# exe:// follows without being told: inside a bundle SDL answers with its
# Resources directory, and beside a bare executable -- a build tree, a test --
# with the directory it is in. The bundle exists only as an installed copy; a
# build tree stays as flat as it is everywhere else.
#
# Everything of ours installs as the Runtime component. The vendored projects
# bring install rules of their own (headers, import libraries, CMake packages),
# and naming the component is what keeps those out of a package -- see
# cmake/PhPackage.cmake.
set(PH_INSTALL_COMPONENT Runtime)

if(APPLE)
    # Named as the application names itself (PH_APP_NAME), with the space: this
    # is what Finder and the Dock show.
    set(PH_BUNDLE_DIR "Phantom Studio.app")
    set(PH_INSTALL_DIR "${PH_BUNDLE_DIR}/Contents/Resources")
    set(PH_INSTALL_BIN_DIR "${PH_BUNDLE_DIR}/Contents/MacOS")
    set(PH_INSTALL_LIB_DIR "${PH_BUNDLE_DIR}/Contents/Frameworks")
elseif(UNIX)
    set(PH_INSTALL_DIR "lib/phantomstudio")
else()
    set(PH_INSTALL_DIR ".")
endif()
# Binaries sit with everything else unless the platform says otherwise.
if(NOT PH_INSTALL_BIN_DIR)
    set(PH_INSTALL_BIN_DIR "${PH_INSTALL_DIR}")
    set(PH_INSTALL_LIB_DIR "${PH_INSTALL_DIR}")
endif()

# Link-time optimisation for what ships, for a build directory that makes
# packages: the engine comes out 18% smaller and no slower. Off otherwise,
# since the engine then takes two minutes to link. Only the installed
# binaries: tests link as before.
option(PH_LTO "Link-time optimisation for the binaries that are installed" OFF)

function(ph_link_time_optimize TARGET_NAME)
    if(NOT PH_LTO)
        return()
    endif()
    # MSVC's /GL objects hold no symbol table, and WINDOWS_EXPORT_ALL_SYMBOLS
    # reads one from them to write the .def: the link fails ("unrecognized
    # file format").
    get_target_property(EXPORT_ALL ${TARGET_NAME} WINDOWS_EXPORT_ALL_SYMBOLS)
    if(MSVC AND EXPORT_ALL)
        return()
    endif()
    set_property(TARGET ${TARGET_NAME} PROPERTY INTERPROCEDURAL_OPTIMIZATION ON)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        # lld cannot read what GCC compiles for it; mold and the GNU linker can.
        get_target_property(LINKER ${TARGET_NAME} LINKER_TYPE)
        if(LINKER STREQUAL "LLD")
            set_property(TARGET ${TARGET_NAME} PROPERTY LINKER_TYPE BFD)
        endif()
        # GCC writes the pieces it optimises to TMPDIR, hundreds of megabytes
        # for the engine: more than a /tmp held in memory may have room for.
        set(TEMP_DIR "${CMAKE_BINARY_DIR}/lto")
        file(MAKE_DIRECTORY "${TEMP_DIR}")
        set_property(TARGET ${TARGET_NAME} PROPERTY CXX_LINKER_LAUNCHER
            "${CMAKE_COMMAND};-E;env;TMPDIR=${TEMP_DIR}")
        # The link inlines across sources again and repeats the compile's
        # late warnings, but no longer knows which code came from a library's
        # header: a string concatenation in mcap or dlib's array then warns
        # here, never in a build without LTO. Every source has had these
        # warnings once already, when it was compiled.
        target_link_options(${TARGET_NAME} PRIVATE
            -Wno-stringop-overflow -Wno-alloc-size-larger-than)
    endif()
endfunction()

# Installs one of the application's own binaries beside the others.
function(ph_install_target TARGET_NAME)
    ph_link_time_optimize(${TARGET_NAME})

    # Installing drops the build tree's run path, which is all absolute paths
    # into this machine. What is left has to find its neighbours by itself.
    if(APPLE)
        get_target_property(TARGET_TYPE ${TARGET_NAME} TYPE)
        if(TARGET_TYPE STREQUAL "EXECUTABLE")
            # Beside itself too: a project exported as a folder has it so.
            set_property(TARGET ${TARGET_NAME} PROPERTY INSTALL_RPATH
                "@executable_path/../Frameworks" "@loader_path")
        else()
            set_property(TARGET ${TARGET_NAME} PROPERTY INSTALL_RPATH
                "@loader_path")
        endif()
    elseif(UNIX)
        set_property(TARGET ${TARGET_NAME} PROPERTY INSTALL_RPATH "$ORIGIN")
    endif()

    install(TARGETS ${TARGET_NAME}
        RUNTIME DESTINATION "${PH_INSTALL_BIN_DIR}"
            COMPONENT ${PH_INSTALL_COMPONENT}
        LIBRARY DESTINATION "${PH_INSTALL_LIB_DIR}"
            COMPONENT ${PH_INSTALL_COMPONENT}
            NAMELINK_SKIP
    )
endfunction()

# Strips the binaries a directory rule installed under DESTINATION, as
# `cmake --install --strip` (and so a package, CPACK_STRIP_FILES) strips the
# targets. A symbol table is a sixth of a binary, and nothing reads it at run
# time: the dynamic symbols stay.
#
# ELF only. An MSVC binary keeps its symbols in a .pdb that is never installed,
# and a Mach-O one is signed as it is installed (cmake/PhMacBundle.cmake),
# which a strip afterwards would break.
function(ph_install_strip DESTINATION)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "" "COMPONENT" "")
    if(NOT ARG_COMPONENT)
        set(ARG_COMPONENT ${PH_INSTALL_COMPONENT})
    endif()
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR NOT CMAKE_STRIP)
        return()
    endif()
    install(CODE "
        set(PH_STRIP \"${CMAKE_STRIP}\")
        set(PH_STRIP_DIR \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${DESTINATION}\")
        include(\"${CMAKE_SOURCE_DIR}/cmake/PhStrip.cmake\")"
        COMPONENT ${ARG_COMPONENT}
    )
endfunction()
