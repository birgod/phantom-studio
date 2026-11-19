cmake_minimum_required(VERSION 3.27)

project(PhantomLightGBM)

ph_plugin_begin(LightGBM)

if(PH_USE_CONAN)
    ph_conan_install(CONFIGS "tools.build:cxxflags=['-DFMT_CONSTEVAL=']")
endif()

find_package(LightGBM CONFIG REQUIRED)

ph_add_plugin(LightGBM
    LINK LightGBM::LightGBM)
