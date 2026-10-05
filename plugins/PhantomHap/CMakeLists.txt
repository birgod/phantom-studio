cmake_minimum_required(VERSION 3.16)

project(PhantomHap C CXX)

ph_plugin_begin(Hap)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(Snappy CONFIG REQUIRED)

# Vendored reference HAP codec (Free BSD licence), compiled as a static lib and
# absorbed into the plugin's shared object. It is two files and reads its own
# frame headers; the only dependency it has is snappy's C interface.
set(HAP_DIR ${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/hap)
if(NOT EXISTS ${HAP_DIR}/source/hap.c)
    message(FATAL_ERROR "hap submodule missing: run `git submodule update --init plugins/PhantomHap/3rdparty/hap`")
endif()

add_library(hap STATIC ${HAP_DIR}/source/hap.c)
target_include_directories(hap PUBLIC ${HAP_DIR}/source)
target_link_libraries(hap PUBLIC Snappy::snappy)
set_target_properties(hap PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    POSITION_INDEPENDENT_CODE ON
)

ph_add_plugin(Hap
    LINK    hap
    INCLUDE ${HAP_DIR}/source)
