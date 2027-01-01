cmake_minimum_required(VERSION 3.27)

project(PhantomOpenVDB)

ph_plugin_begin(OpenVDB)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(OpenVDB CONFIG REQUIRED)

ph_add_plugin(OpenVDB LINK OpenVDB::openvdb)
if(MSVC)
    # One file has more templates in it than an object file has room for.
    target_compile_options(PhantomOpenVDB PRIVATE /bigobj)
endif()
# Its half is Imath's, which the shared precompiled header has settings of its
# own for (PhPrecompiledHeaders).
set_target_properties(PhantomOpenVDB PROPERTIES PH_NO_SHARED_PCH ON)
if(MSVC)
    # Its templates make more sections than an object file has room for otherwise.
    target_compile_options(PhantomOpenVDB PRIVATE /bigobj)
endif()
