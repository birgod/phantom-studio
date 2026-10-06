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
# Everything of ours installs as the Runtime component. The vendored projects
# bring install rules of their own (headers, import libraries, CMake packages),
# and naming the component is what keeps those out of a package -- see
# cmake/PhPackage.cmake.
set(PH_INSTALL_COMPONENT Runtime)

if(UNIX AND NOT APPLE)
    set(PH_INSTALL_DIR "lib/phantomstudio")
else()
    set(PH_INSTALL_DIR ".")
endif()

# Installs one of the application's own binaries beside the others.
function(ph_install_target TARGET_NAME)
    # Installing drops the build tree's run path, which is all absolute paths
    # into this machine. What is left has to find its neighbours by itself.
    if(UNIX AND NOT APPLE)
        set_property(TARGET ${TARGET_NAME} PROPERTY INSTALL_RPATH "$ORIGIN")
    endif()

    install(TARGETS ${TARGET_NAME}
        RUNTIME DESTINATION "${PH_INSTALL_DIR}"
            COMPONENT ${PH_INSTALL_COMPONENT}
        LIBRARY DESTINATION "${PH_INSTALL_DIR}"
            COMPONENT ${PH_INSTALL_COMPONENT}
            NAMELINK_SKIP
    )
endfunction()
