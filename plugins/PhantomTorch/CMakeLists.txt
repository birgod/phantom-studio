cmake_minimum_required(VERSION 3.16)

project(PhantomTorch)

ph_plugin_begin(Torch)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(Torch CONFIG REQUIRED)

ph_add_plugin(Torch
    LINK Torch::Torch)
