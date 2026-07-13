cmake_minimum_required(VERSION 3.16)

project(PhantomOpenCV)

option(PH_ENABLE_OPENCV "Build the PhantomOpenCV plugin" OFF)
if(NOT PH_ENABLE_OPENCV)
    message(STATUS "PhantomOpenCV disabled (set PH_ENABLE_OPENCV=ON to build)")
    return()
endif()

if(USE_CONAN)
    conan_install()
endif()

find_package(OpenCV CONFIG REQUIRED)

file(GLOB INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp)
file(GLOB SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
source_group("" FILES ${SOURCES} ${INCLUDES})

add_library(PhantomOpenCV SHARED ${SOURCES} ${INCLUDES})

# Engine headers (core, scene/graph, ...) come transitively from PhEngine.
target_link_libraries(PhantomOpenCV PRIVATE PhEngine opencv::opencv)

set_target_properties(PhantomOpenCV PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_PLUGIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_PLUGIN_DIR}"
)

if(ENABLE_TESTING)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/test)
endif()
