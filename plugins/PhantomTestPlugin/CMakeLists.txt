cmake_minimum_required(VERSION 3.16)

project(PhantomTestPlugin)

file(GLOB INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp)
file(GLOB SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
source_group("" FILES ${SOURCES} ${INCLUDES})

add_library(PhantomTestPlugin SHARED ${SOURCES} ${INCLUDES})

target_include_directories(PhantomTestPlugin PRIVATE
    "${CMAKE_SOURCE_DIR}/engine/src/core"
)

target_link_libraries(PhantomTestPlugin PRIVATE PhEngine)

set_target_properties(PhantomTestPlugin PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/plugins"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/plugins"
)

target_compile_definitions(PhantomTestPlugin PRIVATE PH_ENGINE_BUILD_DLL)
