# Packaging -- turns an installed build into something to hand to someone else.
#
#   cmake --build <build dir> --target package
#
# builds what is out of date, installs the Runtime component into a staging
# directory and wraps that up: on Windows as an .msi and as a .zip of the same
# tree, which runs from wherever it is unpacked. Both land in dist/.
#
# The .msi is built with the WiX .NET tool, which has to be installed:
#
#   dotnet tool install --global wix --version 5.0.2
#   wix extension add --global WixToolset.UI.wixext/5.0.2
#
# v5 on purpose: from v6 on, using WiX carries a maintenance fee.
#
# Included last, after every directory has declared its install rules.

ph_platform_tag(PH_PACKAGE_PLATFORM)

# Named as the application names itself (PH_APP_NAME), with the space: this is
# what Windows lists the program as, and its folder under Program Files.
set(CPACK_PACKAGE_NAME "Phantom Studio")
set(CPACK_PACKAGE_INSTALL_DIRECTORY "Phantom Studio")
set(CPACK_PACKAGE_VENDOR "Naoto Kondo")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY
    "Plugin-extensible platform integrating 3D / 2D / node-graph scenes")
set(CPACK_PACKAGE_FILE_NAME
    "${PROJECT_NAME}-${PROJECT_VERSION}-${PH_PACKAGE_PLATFORM}")
set(CPACK_PACKAGE_EXECUTABLES "PhantomStudio;Phantom Studio")

# Beside the sources rather than in the build directory, to keep the path
# short. CPack stages the tree under here before wrapping it, and the Qt Quick
# Controls style images are 110 characters deep on their own: under a build
# directory named the way Qt Creator names them the staged copy runs past 260,
# which not every packaging tool gets through (makensis, for one, does not).
set(CPACK_PACKAGE_DIRECTORY "${CMAKE_SOURCE_DIR}/dist")

# Only what this project installs for itself. Without this the vendored
# projects' own install rules run too, and their headers, import libraries and
# CMake packages end up in the package.
set(CPACK_INSTALL_CMAKE_PROJECTS
    "${CMAKE_BINARY_DIR};${PROJECT_NAME};${PH_INSTALL_COMPONENT};/")

if(WIN32)
    set(CPACK_GENERATOR "WIX;ZIP")
    set(CPACK_WIX_VERSION 4)

    # What makes one release replace the last instead of installing beside it.
    # It identifies Phantom Studio to Windows Installer for good: never change
    # it, and never reuse it for anything else.
    set(CPACK_WIX_UPGRADE_GUID "41FB470B-7466-4DF0-9D45-7DA7851C2848")

    set(CPACK_WIX_PRODUCT_ICON
        "${CMAKE_SOURCE_DIR}/branding/dist/windows/icon.ico")
    # One shortcut, straight in the Start menu rather than in a folder of its
    # own holding nothing else.
    set(CPACK_WIX_PROGRAM_MENU_FOLDER ".")

    # The licence page takes .txt or .rtf, going by the extension, and ours has
    # none.
    configure_file("${CMAKE_SOURCE_DIR}/LICENSE"
        "${CMAKE_BINARY_DIR}/LICENSE.txt" COPYONLY)
    set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_BINARY_DIR}/LICENSE.txt")
else()
    set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_SOURCE_DIR}/LICENSE")
endif()

include(CPack)
