cmake_minimum_required(VERSION 3.27)

project(PhantomURG CXX)

ph_plugin_begin(URG)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(urg_library REQUIRED CONFIG)

ph_add_plugin(URG LINK urg_library::urg_library)
