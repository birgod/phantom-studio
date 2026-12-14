cmake_minimum_required(VERSION 3.27)

project(PhantomSpout CXX)

ph_plugin_begin(Spout)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

# SpoutDX (BSD-2-Clause), static and absorbed into the plugin's DLL.
find_package(spout2 CONFIG REQUIRED)

ph_add_plugin(Spout LINK Spout2::SpoutDX)

# Spout's headers pull in windows.h; keep its min/max macros away from the
# standard library in this plugin's own sources.
target_compile_definitions(PhantomSpout PRIVATE NOMINMAX)
