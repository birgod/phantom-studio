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
# No plugin goes in: a set chosen for everyone grows with every plugin (Torch
# alone is 400 MB). Each ships on its own instead, as a .phplugin:
#
#   cmake --build <build dir> --target package_plugins
#
# Every package carries its Qt (cmake/PhLinuxQt.cmake on Linux), so a Linux one
# runs on any distribution whose C library is as new as the build machine's.
#
# Included last, after every directory has declared its install rules.

ph_platform_tag(PH_PACKAGE_PLATFORM)

set(CPACK_PACKAGE_NAME "${PROJECT_NAME}")
set(CPACK_PACKAGE_VENDOR "${PH_APP_VENDOR}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY
    "Plugin-extensible platform integrating 3D / 2D / node-graph scenes")
set(CPACK_PACKAGE_FILE_NAME
    "${PROJECT_NAME}-${PH_VERSION}-${PH_PACKAGE_PLATFORM}")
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
    set(CPACK_GENERATOR "TGZ")
    find_program(PH_DPKG dpkg)
    if(PH_DPKG)
        list(APPEND CPACK_GENERATOR "DEB")
    endif()

    # phantomstudio_<version>_<architecture>.deb, as every other .deb is named.
    # "~" sorts a prerelease before the release it leads to.
    set(CPACK_DEBIAN_FILE_NAME "DEB-DEFAULT")
    if(PH_VERSION_SUFFIX)
        set(CPACK_DEBIAN_PACKAGE_VERSION "${PROJECT_VERSION}~${PH_VERSION_SUFFIX}")
    endif()
    set(CPACK_PACKAGE_CONTACT "${CPACK_PACKAGE_VENDOR}")
    set(CPACK_DEBIAN_PACKAGE_SECTION "graphics")
    # What the binaries link, read out of them by dpkg-shlibdeps: the system's
    # libraries under the Qt that travels along (X11, Wayland, fontconfig ...)
    # included. Relative to the package's root, and /usr is where CPack roots
    # a .deb.
    set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
    set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS_PRIVATE_DIRS
        "usr/${PH_INSTALL_DIR}" "usr/${PH_INSTALL_DIR}/qt/lib")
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

# One .phplugin per plugin built here, from its installed (stripped) bundle.
get_property(PH_PACKAGED_PLUGINS GLOBAL PROPERTY PH_ENABLED_PLUGINS)
file(WRITE "${CMAKE_BINARY_DIR}/PhPackagePluginList.cmake"
    "set(PLUGINS \"${PH_PACKAGED_PLUGINS}\")\n")
add_custom_target(package_plugins
    COMMAND "${CMAKE_COMMAND}"
        -DBUILD_DIR=${CMAKE_BINARY_DIR}
        -DCONFIG=$<CONFIG>
        -DPLUGIN_LIST=${CMAKE_BINARY_DIR}/PhPackagePluginList.cmake
        -DPLUGINS_DIR=${PH_INSTALL_DIR}/plugins
        -DOUT_DIR=${CPACK_PACKAGE_DIRECTORY}
        -DPYTHON=${Python3_EXECUTABLE}
        -DPACKAGER=${CMAKE_SOURCE_DIR}/tools/plugin/package.py
        -P "${CMAKE_SOURCE_DIR}/cmake/PhPackagePlugins.cmake"
    COMMENT "Packaging the plugins as .phplugin"
    VERBATIM
)
