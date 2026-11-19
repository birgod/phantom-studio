cmake_minimum_required(VERSION 3.27)

project(PhantomGPhoto2 CXX)

ph_plugin_begin(GPhoto2)

# libgphoto2 does not build with MSVC. Canon bodies on Windows are PhantomEDSDK's.
if(WIN32)
    message(STATUS "PhantomGPhoto2: libgphoto2 has no Windows build; skipped")
    return()
endif()

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(libgphoto2 REQUIRED CONFIG)
find_package(libusb REQUIRED CONFIG)

# ⚠️ The camera drivers and port libraries are dlopened by libgphoto2 and are not
# link dependencies, so they are copied. Each dlopen looks for its own libraries
# (libgphoto2, libusb) by soname, and finds the ones this module already mapped,
# which is why the module links libusb itself rather than leaving it to the
# bundler to discover.
ph_add_plugin(GPhoto2
    LINK libgphoto2::libgphoto2 libusb::libusb)

# Beside the module, in folders of their own: libgphoto2 opens every file there.
add_custom_command(TARGET PhantomGPhoto2 POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${LIBGPHOTO2_CAMLIBS_DIR}" "$<TARGET_FILE_DIR:PhantomGPhoto2>/camlibs"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${LIBGPHOTO2_IOLIBS_DIR}" "$<TARGET_FILE_DIR:PhantomGPhoto2>/iolibs"
    COMMENT "Bundling the libgphoto2 drivers"
    VERBATIM)

# Linux: without these udev rules and hwdb only root can open a camera (a
# distribution's libgphoto2 package installs the same).
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND LIBGPHOTO2_UDEV_RULES)
    add_custom_command(TARGET PhantomGPhoto2 POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory
            "${PH_PLUGIN_DIR}/GPhoto2/resources"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${LIBGPHOTO2_UDEV_RULES}
            "${PH_PLUGIN_DIR}/GPhoto2/resources/"
        VERBATIM)
endif()
