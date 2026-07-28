cmake_minimum_required(VERSION 3.16)

project(PhantomLightGBM)

ph_plugin_begin(LightGBM)

if(USE_CONAN)
    conan_install(CONFIGS "tools.build:cxxflags=['-DFMT_CONSTEVAL=']")
endif()

find_package(LightGBM CONFIG REQUIRED)

ph_add_plugin(LightGBM
    LINK LightGBM::LightGBM)
