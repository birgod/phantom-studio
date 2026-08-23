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
# ntv2version.h carries the wall-clock time of the configure that wrote it, so
# regenerating it makes every reconfigure rebuild the 79 SDK translation units
# that reach it through ntv2enums.h -- minutes of work to restamp a datetime
# nothing here reads. libajantv2 still writes it once, when it is not there yet.
set(AJANTV2_DISABLE_CONFIGURE_VERSION_FILE ON CACHE BOOL "" FORCE)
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

# VS 2022 17.8 and newer can enable conforming goto scope checks through
# /permissive-. The SDK's Windows system-info implementation predates that
# check and intentionally jumps to one cleanup label across POD declarations.
# Keep the compatibility switch local to the third-party target.
if(MSVC)
    target_compile_options(ajantv2 PRIVATE /Zc:gotoScope-)
endif()

ph_add_plugin(AJANTV2 LINK ajantv2 libyuv::libyuv)

if(WIN32)
    # AJA's Windows headers include windows.h. Do not let its legacy min/max
    # macros replace std::min/std::max in the plugin implementation.
    target_compile_definitions(PhantomAJANTV2 PRIVATE NOMINMAX)
endif()
