cmake_minimum_required(VERSION 3.16)

project(PhantomPython)

option(PH_ENABLE_PYTHON "Build the PhantomPython plugin" OFF)
if(NOT PH_ENABLE_PYTHON)
    message(STATUS "PhantomPython disabled (set PH_ENABLE_PYTHON=ON to build)")
    return()
endif()

if(USE_CONAN)
    conan_install()
endif()

find_package(Python REQUIRED COMPONENTS Interpreter Development)
find_package(pybind11 CONFIG REQUIRED)

file(GLOB INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp)
file(GLOB SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
source_group("" FILES ${SOURCES} ${INCLUDES})

add_library(PhantomPython SHARED ${SOURCES} ${INCLUDES})

target_include_directories(PhantomPython PRIVATE
    "${CMAKE_SOURCE_DIR}/engine/src/core"
    ${Python_INCLUDE_DIRS}
)

# Link against the engine and Python library
target_link_libraries(PhantomPython PRIVATE
    PhEngine
    Python::Python
    pybind11::embed
)

set_target_properties(PhantomPython PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_PLUGIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_PLUGIN_DIR}"
)

if(ENABLE_TESTING)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/test)
endif()
