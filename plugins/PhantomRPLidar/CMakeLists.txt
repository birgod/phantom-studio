cmake_minimum_required(VERSION 3.16)

project(PhantomRPLidar CXX)

ph_plugin_begin(RPLidar)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(rplidar_sdk REQUIRED CONFIG)

ph_add_plugin(RPLidar LINK rplidar_sdk::rplidar_sdk)
