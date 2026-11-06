cmake_minimum_required(VERSION 3.16)

project(PhantomDlib)

ph_plugin_begin(Dlib)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(dlib CONFIG REQUIRED)

ph_add_plugin(Dlib
    LINK dlib::dlib)

# dlib and the OpenBLAS under it are static: keep their symbols to this module.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_options(PhantomDlib PRIVATE "LINKER:--exclude-libs,ALL")
endif()
