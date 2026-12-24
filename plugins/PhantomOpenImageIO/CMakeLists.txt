cmake_minimum_required(VERSION 3.27)

project(PhantomOpenImageIO)

ph_plugin_begin(OpenImageIO)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(OpenImageIO CONFIG REQUIRED)

ph_add_plugin(OpenImageIO LINK OpenImageIO::OpenImageIO)
