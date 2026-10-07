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

# Installs one of the application's own binaries beside the others.
function(ph_install_target TARGET_NAME)
    # Installing drops the build tree's run path, which is all absolute paths
    # into this machine. What is left has to find its neighbours by itself.
    if(APPLE)
        get_target_property(TARGET_TYPE ${TARGET_NAME} TYPE)
        if(TARGET_TYPE STREQUAL "EXECUTABLE")
            set_property(TARGET ${TARGET_NAME} PROPERTY INSTALL_RPATH
                "@executable_path/../Frameworks")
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
