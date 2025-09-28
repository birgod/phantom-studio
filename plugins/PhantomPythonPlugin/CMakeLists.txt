cmake_minimum_required(VERSION 3.16)

project(PhPythonPlugin)

conan_install(
    ${CMAKE_CURRENT_SOURCE_DIR}/conanfile.py
    SETTINGS
            compiler.cppstd=20
)

find_package(Python REQUIRED COMPONENTS Interpreter Development)
find_package(pybind11 CONFIG REQUIRED)

file(GLOB CONAN_FILE ${CMAKE_CURRENT_SOURCE_DIR}/conanfile.py)
file(GLOB INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp)
file(GLOB SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
source_group("" FILES ${CONAN_FILE} ${SOURCES} ${INCLUDES})

add_library(PhPythonPlugin SHARED ${CONAN_FILE} ${SOURCES} ${INCLUDES})

target_include_directories(PhPythonPlugin PRIVATE
    "${CMAKE_SOURCE_DIR}/engine/src/core"
    ${Python_INCLUDE_DIRS}
)

# Link against the engine and Python library
target_link_libraries(PhPythonPlugin PRIVATE
    PhEngine
    Python::Python
    pybind11::embed
)

set_target_properties(PhPythonPlugin PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/plugins"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/plugins"
)
