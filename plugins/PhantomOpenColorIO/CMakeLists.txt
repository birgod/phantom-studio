cmake_minimum_required(VERSION 3.27)

project(PhantomOpenColorIO)

ph_plugin_begin(OpenColorIO)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(OpenColorIO CONFIG REQUIRED)

ph_add_plugin(OpenColorIO LINK OpenColorIO::OpenColorIO)
