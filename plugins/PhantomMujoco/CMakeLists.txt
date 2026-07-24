cmake_minimum_required(VERSION 3.16)

project(PhantomMujoco)

option(PH_ENABLE_MUJOCO "Build the PhantomMujoco plugin" OFF)
if(NOT PH_ENABLE_MUJOCO)
    message(STATUS "PhantomMujoco disabled (set PH_ENABLE_MUJOCO=ON to build)")
    return()
endif()

if(USE_CONAN)
    conan_install()
endif()

find_package(mujoco CONFIG REQUIRED)
find_package(pugixml CONFIG REQUIRED)

file(GLOB INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp)
file(GLOB SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
source_group("" FILES ${SOURCES} ${INCLUDES})

add_library(PhantomMujoco SHARED ${SOURCES} ${INCLUDES})

target_include_directories(PhantomMujoco PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

target_link_libraries(PhantomMujoco PRIVATE PhEngine mujoco::mujoco
    pugixml::pugixml)

set_target_properties(PhantomMujoco PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_PLUGIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_PLUGIN_DIR}"
)

if(ENABLE_TESTING)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/test)
endif()
