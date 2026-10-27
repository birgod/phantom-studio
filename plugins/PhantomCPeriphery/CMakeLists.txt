cmake_minimum_required(VERSION 3.16)

project(PhantomCPeriphery C CXX)

# Support plugin for the Linux SBC board plugins. Its manifest defaults it off;
# enabling Raspberry Pi or Jetson turns it on, because they declare it with
# link = true (see cmake/PhPlugin.cmake).
ph_plugin_begin(CPeriphery)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(STATUS "PhantomCPeriphery requires Linux; skipping")
    return()
endif()

if(PH_USE_CONAN)
    ph_conan_install()
endif()

# c-periphery (MIT), static and absorbed into this plugin's shared object. No
# LGPL libgpiod dependency. Its headers stay private to this plugin; board
# plugins only see PhCPeripheryHeaderResource.
find_package(periphery CONFIG REQUIRED)

ph_add_plugin(CPeriphery
    LINK periphery::periphery)
