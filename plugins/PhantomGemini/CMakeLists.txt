cmake_minimum_required(VERSION 3.16)

project(PhantomGemini)

option(PH_ENABLE_GEMINI "Build the PhantomGemini plugin" OFF)
if(NOT PH_ENABLE_GEMINI)
    message(STATUS "PhantomGemini disabled (set PH_ENABLE_GEMINI=ON to build)")
    return()
endif()

file(GLOB INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp)
file(GLOB SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
source_group("" FILES ${SOURCES} ${INCLUDES})

add_library(PhantomGemini SHARED ${SOURCES} ${INCLUDES})

# Gemini API calls use PhHttpClient over raw HTTPS; no SDK dependency is pulled
# into Core or this plugin.
target_link_libraries(PhantomGemini PRIVATE PhEngine)

set_target_properties(PhantomGemini PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_PLUGIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_PLUGIN_DIR}"
)
