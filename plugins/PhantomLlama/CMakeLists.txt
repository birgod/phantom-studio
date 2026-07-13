cmake_minimum_required(VERSION 3.16)

project(PhantomLlama)

option(PH_ENABLE_LLAMA "Build the PhantomLlama plugin" OFF)
if(NOT PH_ENABLE_LLAMA)
    message(STATUS "PhantomLlama disabled (set PH_ENABLE_LLAMA=ON to build)")
    return()
endif()

if(USE_CONAN)
    conan_install()
endif()

# Target/name confirmed against the conan-center llama-cpp recipe.
find_package(llama-cpp CONFIG REQUIRED)

file(GLOB INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp)
file(GLOB SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
source_group("" FILES ${SOURCES} ${INCLUDES})

add_library(PhantomLlama SHARED ${SOURCES} ${INCLUDES})

# Engine headers (AI types, provider) come transitively from PhEngine.
target_link_libraries(PhantomLlama PRIVATE PhEngine llama-cpp::llama-cpp)

set_target_properties(PhantomLlama PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_PLUGIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_PLUGIN_DIR}"
)

if(ENABLE_TESTING)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/test)
endif()
