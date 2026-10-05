cmake_minimum_required(VERSION 3.16)

project(PhantomOpenCV)

ph_plugin_begin(OpenCV)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(OpenCV CONFIG REQUIRED)

ph_add_plugin(OpenCV
    LINK opencv::opencv)
