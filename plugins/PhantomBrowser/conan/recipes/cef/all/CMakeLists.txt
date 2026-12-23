cmake_minimum_required(VERSION 3.27)
project(cef_dll_wrapper CXX)

# The C++ side of CEF, which it ships as source: every class of its headers
# over the C interface of libcef. Built here rather than by CEF's own CMake
# files, which choose the runtime library, the architecture and the SDK
# themselves and stop at any compiler's new warning.
file(GLOB_RECURSE SOURCES "${CEF_SRC_DIR}/libcef_dll/*.cc")
if(APPLE)
    enable_language(OBJCXX)
    file(GLOB_RECURSE OBJCXX_SOURCES "${CEF_SRC_DIR}/libcef_dll/*.mm")
    list(APPEND SOURCES ${OBJCXX_SOURCES})
else()
    # Where libcef is linked, not opened by path.
    list(FILTER SOURCES EXCLUDE REGEX "/libcef_dll_dylib\\.cc$")
endif()
if(NOT WIN32)
    list(FILTER SOURCES EXCLUDE REGEX "_win\\.cc$")
endif()

add_library(cef_dll_wrapper STATIC ${SOURCES})
target_compile_features(cef_dll_wrapper PUBLIC cxx_std_20)
target_include_directories(cef_dll_wrapper PRIVATE "${CEF_SRC_DIR}")
target_compile_definitions(cef_dll_wrapper PRIVATE WRAPPING_CEF_SHARED
    __STDC_CONSTANT_MACROS __STDC_FORMAT_MACROS)
if(MSVC)
    target_compile_definitions(cef_dll_wrapper PRIVATE
        NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE _HAS_EXCEPTIONS=0)
    target_compile_options(cef_dll_wrapper PRIVATE /utf-8)
else()
    target_compile_options(cef_dll_wrapper PRIVATE
        -fno-strict-aliasing -fvisibility=hidden)
endif()

install(TARGETS cef_dll_wrapper ARCHIVE DESTINATION lib)
