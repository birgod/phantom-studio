cmake_minimum_required(VERSION 3.16)

project(PhantomFtdi CXX)

ph_plugin_begin(Ftdi)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(LibFTDI1 CONFIG REQUIRED)

# libftdi (LGPL-2.1) is linked dynamically and vendored into the bundle by
# ph_add_plugin's default GET_RUNTIME_DEPENDENCIES pass, together with its
# COPYING.LIB -- so a .phplugin handed to someone else carries the licence and
# the replaceable shared object side by side.
ph_add_plugin(Ftdi LINK libftdi::libftdi)
