cmake_minimum_required(VERSION 3.27)

project(PhantomVST3 CXX)

ph_plugin_begin(VST3)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(vst3-pluginterfaces CONFIG REQUIRED)

ph_add_plugin(VST3 LINK vst3::pluginterfaces)
