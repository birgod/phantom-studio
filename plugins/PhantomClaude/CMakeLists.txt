cmake_minimum_required(VERSION 3.16)

project(PhantomClaude)

option(PH_ENABLE_CLAUDE "Build the PhantomClaude plugin" OFF)
if(NOT PH_ENABLE_CLAUDE)
    message(STATUS "PhantomClaude disabled (set PH_ENABLE_CLAUDE=ON to build)")
    return()
endif()

file(GLOB INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp)
file(GLOB SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
source_group("" FILES ${SOURCES} ${INCLUDES})

add_library(PhantomClaude SHARED ${SOURCES} ${INCLUDES})

# Engine headers (AI types, HTTP client, nlohmann) come transitively from
# PhEngine; the provider talks to the Claude API over raw HTTPS (no SDK).
target_link_libraries(PhantomClaude PRIVATE PhEngine)

set_target_properties(PhantomClaude PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_PLUGIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_PLUGIN_DIR}"
)
