cmake_minimum_required(VERSION 3.27)

project(PhantomHap C CXX)

ph_plugin_begin(Hap)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

# Reference HAP codec (BSD-2-Clause), static and absorbed into the plugin's
# shared object together with snappy, the only dependency it has.
find_package(hap CONFIG REQUIRED)

ph_add_plugin(Hap
    LINK hap::hap)
