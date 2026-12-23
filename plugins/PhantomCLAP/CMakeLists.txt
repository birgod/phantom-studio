cmake_minimum_required(VERSION 3.27)

project(PhantomCLAP CXX)

ph_plugin_begin(CLAP)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(clap CONFIG REQUIRED)

ph_add_plugin(CLAP LINK clap::clap)
