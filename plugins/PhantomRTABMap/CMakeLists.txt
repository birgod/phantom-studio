cmake_minimum_required(VERSION 3.27)

project(PhantomRTABMap)

ph_plugin_begin(RTABMap)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(RTABMap CONFIG REQUIRED)

ph_add_plugin(RTABMap
    LINK rtabmap::rtabmap)
# PCL's package hands its users -mcrc32, which the shared precompiled header
# (PhPrecompiledHeaders) was not built with.
set_target_properties(PhantomRTABMap PROPERTIES PH_NO_SHARED_PCH ON)
