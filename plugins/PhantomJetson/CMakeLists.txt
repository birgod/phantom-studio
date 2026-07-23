cmake_minimum_required(VERSION 3.16)

project(PhantomJetson C CXX)

option(PH_ENABLE_JETSON "Build the PhantomJetson plugin" OFF)
if(NOT PH_ENABLE_JETSON)
    message(STATUS "PhantomJetson disabled (set PH_ENABLE_JETSON=ON to build)")
    return()
endif()

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(STATUS "PhantomJetson requires Linux; skipping")
    return()
endif()

file(GLOB INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp)
file(GLOB SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
source_group("" FILES ${SOURCES} ${INCLUDES})

add_library(PhantomJetson SHARED ${SOURCES} ${INCLUDES})

target_include_directories(PhantomJetson PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

# The shared c-periphery backend lives in the PhantomCPeriphery plugin; linking
# it brings in PhCPeripheryProvider and its include path (PUBLIC). $ORIGIN rpath
# lets the loader find libPhantomCPeriphery.so beside this plugin at runtime.
target_link_libraries(PhantomJetson PRIVATE PhEngine PhantomCPeriphery)

set_target_properties(PhantomJetson PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_PLUGIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_PLUGIN_DIR}"
    INSTALL_RPATH "$ORIGIN"
)

if(ENABLE_TESTING)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/test)
endif()
