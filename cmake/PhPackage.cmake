# Packaging -- turns an installed build into something to hand to someone else.
#
#   cmake --build <build dir> --target package
#
# builds what is out of date, installs the Runtime component into a staging
# directory and wraps that up. Everything lands in dist/.
#
#   Windows  an installer (NSIS, which has to be installed: `scoop install
#            nsis`) and a .zip of the same tree, which runs from wherever it is
#            unpacked.
#   Linux    a .tar.gz of the tree, and a .deb where there is a dpkg to build
#            one for.
#   macOS    a disk image holding the application, to be dragged out of it.
#
# NSIS because it asks nothing of whoever ships with it: WiX carries a
# maintenance fee from v6 on, and Inno Setup asks commercial users to buy a
# licence from 6.5 on.
#
# A Linux package is for the distribution it was built on, and for nothing
# older: the binaries ask for the C library they were linked against, and Qt
# is the distribution's own rather than a copy carried along. So a .deb for
# Raspberry Pi OS is built on Raspberry Pi OS.
#
# A macOS one carries its Qt with it, and runs on whatever that Qt and the
# libraries under it were built for (cmake/PhMacDeploy.cmake says which). For
# Homebrew's that is the macOS of the machine that built the package; Qt's own
# binaries reach back further.
#
# Included last, after every directory has declared its install rules.

ph_platform_tag(PH_PACKAGE_PLATFORM)

set(CPACK_PACKAGE_NAME "${PROJECT_NAME}")
set(CPACK_PACKAGE_VENDOR "${PH_APP_VENDOR}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY
    "Plugin-extensible platform integrating 3D / 2D / node-graph scenes")
set(CPACK_PACKAGE_FILE_NAME
    "${PROJECT_NAME}-${PROJECT_VERSION}-${PH_PACKAGE_PLATFORM}")
# Beside the sources rather than in the build directory, to keep the path
# short. CPack stages the tree under here before wrapping it, makensis cannot
# open a path past 260 characters, and the Qt Quick Controls style images are
# 110 deep on their own: under a build directory named the way Qt Creator names
# them, the staged copy does not fit.
set(CPACK_PACKAGE_DIRECTORY "${CMAKE_SOURCE_DIR}/dist")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_SOURCE_DIR}/LICENSE")

# Only what this project installs for itself. Without this the vendored
# projects' own install rules run too, and their headers, import libraries and
# CMake packages end up in the package.
set(CPACK_INSTALL_CMAKE_PROJECTS
    "${CMAKE_BINARY_DIR};${PROJECT_NAME};${PH_INSTALL_COMPONENT};/")

# Installed as `cmake --install --strip` does: without the symbol tables, which
# were a sixth of the application on Linux. A build tree keeps them.
set(CPACK_STRIP_FILES ON)

# Named as the application names itself (PH_APP_NAME), with the space: this is
# the folder under Program Files and in the Start menu.
set(CPACK_PACKAGE_INSTALL_DIRECTORY "Phantom Studio")

# No version in the key. It is how an installer finds the copy already on the
# machine, and with the version in it every release would install beside the
# last one instead of replacing it.
set(CPACK_PACKAGE_INSTALL_REGISTRY_KEY "${PROJECT_NAME}")

if(WIN32)
    set(CPACK_GENERATOR "NSIS;ZIP")

    set(CPACK_NSIS_PACKAGE_NAME "Phantom Studio")
    set(CPACK_NSIS_DISPLAY_NAME "Phantom Studio")
    set(CPACK_NSIS_MUI_ICON "${CMAKE_SOURCE_DIR}/branding/dist/windows/icon.ico")
    set(CPACK_NSIS_MUI_UNIICON "${CPACK_NSIS_MUI_ICON}")
    # The Start menu shortcut, as a menu link rather than through
    # CPACK_PACKAGE_EXECUTABLES: that one looks for the executable in bin/, and
    # ours sits at the top of the tree.
    set(CPACK_NSIS_MENU_LINKS "PhantomStudio.exe" "Phantom Studio")
    set(CPACK_NSIS_INSTALLED_ICON_NAME "PhantomStudio.exe")
    set(CPACK_NSIS_ENABLE_UNINSTALL_BEFORE_INSTALL ON)
    set(CPACK_NSIS_MANIFEST_DPI_AWARE ON)
    set(CPACK_NSIS_COMPRESSOR "/SOLID lzma")
elseif(UNIX AND NOT APPLE)
    if(NOT PH_USE_SYSTEM_QT)
        message(WARNING
            "A Linux package does not carry Qt along, and Conan's Qt is not the "
            "distribution's: configure with PH_USE_SYSTEM_QT=ON to package")
    endif()
    set(CPACK_GENERATOR "TGZ")
    find_program(PH_DPKG dpkg)
    if(PH_DPKG)
        list(APPEND CPACK_GENERATOR "DEB")
    endif()

    # phantomstudio_<version>_<architecture>.deb, as every other .deb is named.
    set(CPACK_DEBIAN_FILE_NAME "DEB-DEFAULT")
    set(CPACK_PACKAGE_CONTACT "${CPACK_PACKAGE_VENDOR}")
    set(CPACK_DEBIAN_PACKAGE_SECTION "graphics")
    # What the binaries link, read out of them by dpkg-shlibdeps. It finds our
    # own libraries through $ORIGIN. The ones a plugin carries have none: they
    # find one another because the engine loads them in order (the manifest's
    # preload), which nothing reading the files can know, so it is told where
    # they are. Relative to the package's root, and /usr is where CPack roots a
    # .deb.
    set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
    get_property(PH_PLUGIN_LIBRARY_DIRS GLOBAL PROPERTY PH_PLUGIN_LIBRARY_DIRS)
    foreach(PH_LIBRARY_DIR ${PH_PLUGIN_LIBRARY_DIRS})
        list(APPEND CPACK_DEBIAN_PACKAGE_SHLIBDEPS_PRIVATE_DIRS
            "usr/${PH_LIBRARY_DIR}")
    endforeach()

    # What Qt loads by name instead, which no binary records: handed to
    # PhPackageDeb.cmake, which turns it into package names when the .deb is
    # made.
    find_package(Qt6 QUIET COMPONENTS Qml)
    if(TARGET Qt6::qmlimportscanner)
        get_target_property(CPACK_PH_QML_IMPORT_SCANNER
            Qt6::qmlimportscanner LOCATION)
    endif()
    set(CPACK_PH_QML_SOURCES
        "${CMAKE_SOURCE_DIR}/editor/src"
        "${CMAKE_SOURCE_DIR}/editor/styles")
    set(CPACK_PH_QT_QML_DIR "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_QML}")
    set(CPACK_PH_QT_PLUGINS_DIR "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_PLUGINS}")
    set(CPACK_PROJECT_CONFIG_FILE "${CMAKE_CURRENT_LIST_DIR}/PhPackageDeb.cmake")
elseif(APPLE)
    # The bundle is made and signed as it is installed (cmake/PhMacBundle.cmake),
    # so what goes into the image is the application as it will run.
    set(CPACK_GENERATOR "DragNDrop")
    # What the mounted image is called in Finder.
    set(CPACK_DMG_VOLUME_NAME "Phantom Studio")
    # No licence to agree to before the image opens: it is in the bundle and
    # in the About dialog.
    set(CPACK_DMG_SLA_USE_RESOURCE_FILE_LICENSE OFF)
endif()

include(CPack)
