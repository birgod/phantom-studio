cmake_minimum_required(VERSION 3.16)

project(PhantomASIO CXX)

list(APPEND CMAKE_MODULE_PATH ${CMAKE_CURRENT_SOURCE_DIR}/cmake)

ph_plugin_begin(ASIO)

# ASIO is a Windows driver model, so there is no plugin to build anywhere
# else. The half of it that knows nothing about Windows -- the sample formats,
# and everything a stream does with a driver -- is still tested wherever the
# engine is, against a driver that is not one: that half is most of the code,
# and the machines that build this repository most often are not Windows.
if(NOT WIN32)
    if(PH_ENABLE_TESTING)
        add_subdirectory(test)
    endif()
    return()
endif()

find_package(AsioSdk)

if(NOT AsioSdk_FOUND)
    message(STATUS "PhantomASIO: ASIO SDK not found, skipping (set ASIO_SDK_DIR)")
    return()
endif()

ph_add_plugin(ASIO
    LINK    ole32 advapi32 user32
    INCLUDE ${ASIOSDK_INCLUDE_DIR})
