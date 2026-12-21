cmake_minimum_required(VERSION 3.27)

project(PhantomGo)

ph_plugin_begin(Go)

list(APPEND CMAKE_MODULE_PATH ${CMAKE_CURRENT_SOURCE_DIR}/cmake)
include(FindGo)

if(NOT GO_FOUND)
    message(STATUS "PhantomGo: no usable Go toolchain, skipping")
    return()
endif()

ph_add_plugin(Go)
