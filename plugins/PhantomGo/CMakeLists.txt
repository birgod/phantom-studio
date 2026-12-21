cmake_minimum_required(VERSION 3.27)

project(PhantomGo)

ph_plugin_begin(Go)

list(APPEND CMAKE_MODULE_PATH ${CMAKE_CURRENT_SOURCE_DIR}/cmake)
include(FindGo)

if(NOT GO_FOUND)
    message(STATUS "PhantomGo: no usable Go toolchain, skipping")
    return()
endif()

# The `phantom` module every script is built with: the runtime, and the generator
# that reads the scripts.
ph_add_plugin(Go PAYLOADS go)

target_compile_definitions(PhantomGo
    PRIVATE PH_GO="${GO_EXECUTABLE}"
            PH_GO_RUNTIME_DIR="${CMAKE_CURRENT_SOURCE_DIR}/go")
