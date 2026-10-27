cmake_minimum_required(VERSION 3.16)

project(PhantomAJANTV2 CXX)

ph_plugin_begin(AJANTV2)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(libyuv REQUIRED CONFIG)
# libajantv2 (MIT), static and absorbed into this plugin's shared object.
find_package(ajantv2 CONFIG REQUIRED)

ph_add_plugin(AJANTV2 LINK AJA::ajantv2 libyuv::libyuv)

if(WIN32)
    # AJA's Windows headers include windows.h. Do not let its legacy min/max
    # macros replace std::min/std::max in the plugin implementation.
    target_compile_definitions(PhantomAJANTV2 PRIVATE NOMINMAX)
endif()
