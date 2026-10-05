cmake_minimum_required(VERSION 3.16)

project(PhantomAssimp)

ph_plugin_begin(Assimp)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(assimp CONFIG REQUIRED)

ph_add_plugin(Assimp LINK assimp::assimp)
