cmake_minimum_required(VERSION 3.16)

project(PhantomTest)

file(GLOB INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp)
file(GLOB SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
source_group("" FILES ${SOURCES} ${INCLUDES})

add_library(PhantomTest SHARED ${SOURCES} ${INCLUDES})

target_include_directories(PhantomTest PRIVATE
    "${CMAKE_SOURCE_DIR}/engine/src/core"
)

target_link_libraries(PhantomTest PRIVATE PhEngine)

set_target_properties(PhantomTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/plugins"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/plugins"
)
