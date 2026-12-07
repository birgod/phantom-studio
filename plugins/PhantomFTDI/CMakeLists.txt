cmake_minimum_required(VERSION 3.27)

project(PhantomFTDI CXX)

ph_plugin_begin(FTDI)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(LibFTDI1 CONFIG REQUIRED)

# libftdi (LGPL-2.1) is linked dynamically and vendored into the bundle by
# ph_add_plugin's default GET_RUNTIME_DEPENDENCIES pass, together with its
# COPYING.LIB -- so a .phplugin handed to someone else carries the licence and
# the replaceable shared object side by side.
#
# On Windows a DLL has no rpath to say where its dependencies are, so the pass
# is pointed at the packages' bin folders: without them ftdi1.dll and
# libusb-1.0.dll stay behind and the module fails to load. Read here, right
# after this plugin's own install, while the generated files are still its.
ph_add_plugin(FTDI
    LINK libftdi::libftdi
    RUNTIME_DIRS ${libftdi_BIN_DIRS_RELEASE} ${libusb_BIN_DIRS_RELEASE})
