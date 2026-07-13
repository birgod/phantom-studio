cmake_minimum_required(VERSION 3.16)

project(PhantomJolt)

option(PH_ENABLE_JOLT "Build the PhantomJolt plugin" OFF)
if(NOT PH_ENABLE_JOLT)
    message(STATUS "PhantomJolt disabled (set PH_ENABLE_JOLT=ON to build)")
    return()
endif()

if(USE_CONAN)
    conan_install()
endif()

find_package(Jolt CONFIG REQUIRED)

file(GLOB INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp)
file(GLOB SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
source_group("" FILES ${SOURCES} ${INCLUDES})

add_library(PhantomJolt SHARED ${SOURCES} ${INCLUDES})

target_include_directories(PhantomJolt PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

target_link_libraries(PhantomJolt PRIVATE PhEngine Jolt::Jolt)

set_target_properties(PhantomJolt PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_PLUGIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_PLUGIN_DIR}"
)

if(ENABLE_TESTING)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/test)
endif()
