cmake_minimum_required(VERSION 3.27)

project(PhantomRealsense CXX)

ph_plugin_begin(Realsense)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(realsense2 REQUIRED CONFIG)

ph_add_plugin(Realsense LINK librealsense::librealsense)
