# What turns the installed tree into an application on macOS: the bundle's
# Info.plist and icon, Qt, and a signature over the result. The layout itself
# is cmake/PhInstall.cmake's.
#
# Included after every directory has declared its install rules, and not from
# studio/ where the executable is: install rules run in the order they were
# declared, and the last two steps here have to see the finished bundle --
# macdeployqt reads every library in it, and a signature seals every file.

if(NOT APPLE)
    return()
endif()

configure_file("${CMAKE_SOURCE_DIR}/branding/dist/macos/Info.plist.in"
    "${CMAKE_BINARY_DIR}/Info.plist" @ONLY)
install(FILES "${CMAKE_BINARY_DIR}/Info.plist"
    DESTINATION "${PH_BUNDLE_DIR}/Contents"
    COMPONENT ${PH_INSTALL_COMPONENT}
)
# Under the name Info.plist asks for (CFBundleIconFile).
install(FILES "${CMAKE_SOURCE_DIR}/branding/dist/macos/icon.icns"
    DESTINATION "${PH_INSTALL_DIR}"
    RENAME PhantomStudio.icns
    COMPONENT ${PH_INSTALL_COMPONENT}
)

if(NOT TARGET Qt6::macdeployqt)
    message(WARNING
        "macdeployqt was not found: an installed PhantomStudio will be "
        "missing the Qt runtime")
    return()
endif()

# The rest happens to the installed copy, once it is all there.
install(CODE "
    set(PH_BUNDLE \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${PH_BUNDLE_DIR}\")
    set(PH_MACDEPLOYQT \"$<TARGET_FILE:Qt6::macdeployqt>\")
    set(PH_QML_DIRS
        \"${CMAKE_SOURCE_DIR}/editor/src\"
        \"${CMAKE_SOURCE_DIR}/editor/styles\")
    include(\"${CMAKE_SOURCE_DIR}/cmake/PhMacDeploy.cmake\")
    "
    COMPONENT ${PH_INSTALL_COMPONENT}
)
