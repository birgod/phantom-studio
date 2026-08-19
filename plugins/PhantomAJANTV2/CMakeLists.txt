cmake_minimum_required(VERSION 3.16)

project(PhantomAJANTV2 CXX)

ph_plugin_begin(AJANTV2)

find_package(libyuv REQUIRED CONFIG)

# libajantv2 is this plugin's implementation detail. Only the SDK library is
# needed; its demos, tools, tests and Linux driver are separate products.
set(AJANTV2_DISABLE_DEMOS ON CACHE BOOL "" FORCE)
set(AJANTV2_DISABLE_DRIVER ON CACHE BOOL "" FORCE)
set(AJANTV2_DISABLE_TESTS ON CACHE BOOL "" FORCE)
set(AJANTV2_DISABLE_TOOLS ON CACHE BOOL "" FORCE)
set(AJANTV2_BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(AJANTV2_DISABLE_PLUGIN_LOAD ON CACHE BOOL "" FORCE)
set(AJA_INSTALL_CMAKE OFF CACHE BOOL "" FORCE)
set(AJA_INSTALL_HEADERS OFF CACHE BOOL "" FORCE)
set(AJA_INSTALL_LIBS OFF CACHE BOOL "" FORCE)
set(AJA_INSTALL_MISC OFF CACHE BOOL "" FORCE)
set(LIBAJANTV2_DIR "${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/libajantv2")

# CMake 4 leaves this empty unless a caller selected an SDK. libajantv2 parses
# the SDK directory name, so give it the actual platform SDK on macOS.
if(APPLE AND NOT CMAKE_OSX_SYSROOT)
    execute_process(
        COMMAND xcrun --sdk macosx --show-sdk-path
        OUTPUT_VARIABLE CMAKE_OSX_SYSROOT
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET)
    set(CMAKE_OSX_SYSROOT "${CMAKE_OSX_SYSROOT}" CACHE STRING
        "macOS SDK path" FORCE)
endif()

add_subdirectory(3rdparty/libajantv2 EXCLUDE_FROM_ALL)

ph_add_plugin(AJANTV2 LINK ajantv2 libyuv::libyuv)
