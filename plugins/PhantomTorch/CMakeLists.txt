cmake_minimum_required(VERSION 3.16)

project(PhantomTorch)

option(PH_ENABLE_TORCH "Build the PhantomTorch (libtorch) plugin" OFF)
if(NOT PH_ENABLE_TORCH)
    message(STATUS "PhantomTorch disabled (set PH_ENABLE_TORCH=ON to build)")
    return()
endif()

if(USE_CONAN)
    conan_install()
endif()

find_package(Torch CONFIG REQUIRED)

file(GLOB INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp)
file(GLOB SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
source_group("" FILES ${SOURCES} ${INCLUDES})

add_library(PhantomTorch SHARED ${SOURCES} ${INCLUDES})

# Engine headers (PhMlBackend, PhTensor, ...) come transitively from PhEngine.
target_link_libraries(PhantomTorch PRIVATE PhEngine Torch::Torch)

set_target_properties(PhantomTorch PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_PLUGIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_PLUGIN_DIR}"
)

if(ENABLE_TESTING)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/test)
endif()
