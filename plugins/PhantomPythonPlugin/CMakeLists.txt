cmake_minimum_required(VERSION 3.16)

project(PhPythonPlugin)

# Find Python libraries and headers
find_package(Python REQUIRED COMPONENTS Interpreter Development)

file(GLOB INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp)
file(GLOB SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
source_group("" FILES ${SOURCES} ${INCLUDES})

add_library(PhPythonPlugin SHARED ${SOURCES} ${INCLUDES})

target_include_directories(PhPythonPlugin PRIVATE
    "${CMAKE_SOURCE_DIR}/engine/src/core"
    ${Python_INCLUDE_DIRS}
)

# Link against the engine and Python library
target_link_libraries(PhPythonPlugin PRIVATE
    PhEngine
    Python::Python
)

set_target_properties(PhPythonPlugin PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/plugins"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/plugins"
)

target_compile_definitions(PhPythonPlugin PRIVATE PH_ENGINE_BUILD_DLL)
