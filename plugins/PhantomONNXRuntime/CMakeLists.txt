cmake_minimum_required(VERSION 3.16)

project(PhantomONNXRuntime)

option(PH_ENABLE_ONNXRUNTIME "Build the PhantomONNXRuntime plugin" OFF)
if(NOT PH_ENABLE_ONNXRUNTIME)
    message(STATUS "PhantomONNXRuntime disabled (set PH_ENABLE_ONNXRUNTIME=ON to build)")
    return()
endif()

if(USE_CONAN)
    conan_install()
endif()

find_package(onnxruntime CONFIG REQUIRED)

file(GLOB INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp)
file(GLOB SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
source_group("" FILES ${SOURCES} ${INCLUDES})

add_library(PhantomONNXRuntime SHARED ${SOURCES} ${INCLUDES})

# Engine headers (PhMlBackend, PhTensor, ...) come transitively from PhEngine.
target_link_libraries(PhantomONNXRuntime PRIVATE PhEngine onnxruntime::onnxruntime)

set_target_properties(PhantomONNXRuntime PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_PLUGIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_PLUGIN_DIR}"
)

if(ENABLE_TESTING)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/test)
endif()
