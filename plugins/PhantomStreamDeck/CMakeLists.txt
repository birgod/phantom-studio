cmake_minimum_required(VERSION 3.27)

project(PhantomStreamDeck CXX)

ph_plugin_begin(StreamDeck)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(hidapi CONFIG REQUIRED)

# The kernel's own hidraw on Linux: the package's other half there goes through
# libusb, which takes the device away from the kernel and is LGPL.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(PH_STREAMDECK_HIDAPI hidapi::hidraw)
else()
    set(PH_STREAMDECK_HIDAPI hidapi::hidapi)
endif()

ph_add_plugin(StreamDeck LINK ${PH_STREAMDECK_HIDAPI})
