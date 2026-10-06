# Packaging -- turns an installed build into something to hand to someone else.
#
#   cmake --build <build dir> --target package
#
# builds what is out of date, installs the Runtime component into a staging
# directory and wraps that up: on Windows as an installer (NSIS, which has to be
# installed: `scoop install nsis`) and as a .zip of the same tree, which runs
# from wherever it is unpacked. Both land in dist/.
#
# NSIS because it asks nothing of whoever ships with it: WiX carries a
# maintenance fee from v6 on, and Inno Setup asks commercial users to buy a
# licence from 6.5 on.
#
# Included last, after every directory has declared its install rules.

ph_platform_tag(PH_PACKAGE_PLATFORM)

set(CPACK_PACKAGE_NAME "${PROJECT_NAME}")
set(CPACK_PACKAGE_VENDOR "Naoto Kondo")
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
endif()

include(CPack)
