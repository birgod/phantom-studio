cmake_minimum_required(VERSION 3.16)

project(PhantomOpenAI)

option(PH_ENABLE_OPENAI "Build the PhantomOpenAI plugin" OFF)
if(NOT PH_ENABLE_OPENAI)
    message(STATUS "PhantomOpenAI disabled (set PH_ENABLE_OPENAI=ON to build)")
    return()
endif()

file(GLOB INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp)
file(GLOB SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
source_group("" FILES ${SOURCES} ${INCLUDES})

add_library(PhantomOpenAI SHARED ${SOURCES} ${INCLUDES})

# Keep SDK dependencies out of Core. OpenAI API calls use PhHttpClient over raw
# HTTPS; Codex integration is registered as a CLI provider name.
target_link_libraries(PhantomOpenAI PRIVATE PhEngine)

set_target_properties(PhantomOpenAI PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_PLUGIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_PLUGIN_DIR}"
)
