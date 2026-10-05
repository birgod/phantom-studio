cmake_minimum_required(VERSION 3.16)

project(PhantomJolt)

ph_plugin_begin(Jolt)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(Jolt CONFIG REQUIRED)

ph_add_plugin(Jolt
    LINK Jolt::Jolt)

# Jolt's headers use SSE4.2 intrinsics by default, and the package exports no
# compile options for them, so a consumer has to ask for the same instruction
# set the library itself was built against. Public so tests inherit it.
if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|amd64")
    if(MSVC)
        target_compile_options(PhantomJolt PUBLIC /arch:SSE4.2)
    else()
        target_compile_options(PhantomJolt PUBLIC -msse4.2 -mpopcnt)
    endif()
endif()
