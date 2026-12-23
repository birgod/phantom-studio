cmake_minimum_required(VERSION 3.27)

project(PhantomSoundFont CXX)

ph_plugin_begin(SoundFont)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(tinysoundfont CONFIG REQUIRED)

ph_add_plugin(SoundFont LINK tinysoundfont::tinysoundfont)
