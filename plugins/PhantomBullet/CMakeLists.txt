cmake_minimum_required(VERSION 3.16)

project(PhantomBullet)

option(PH_ENABLE_BULLET "Build the PhantomBullet plugin" OFF)
if(NOT PH_ENABLE_BULLET)
    message(STATUS "PhantomBullet disabled (set PH_ENABLE_BULLET=ON to build)")
    return()
endif()

if(USE_CONAN)
    conan_install()
endif()

find_package(Bullet CONFIG REQUIRED)

file(GLOB INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp)
file(GLOB SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
source_group("" FILES ${SOURCES} ${INCLUDES})

add_library(PhantomBullet SHARED ${SOURCES} ${INCLUDES})

target_include_directories(PhantomBullet PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

target_link_libraries(PhantomBullet PRIVATE PhEngine Bullet::Bullet)

set_target_properties(PhantomBullet PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_PLUGIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_PLUGIN_DIR}"
)

if(ENABLE_TESTING)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/test)
endif()
