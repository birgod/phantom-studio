cmake_minimum_required(VERSION 3.16)

project(PhantomPCL)

option(PH_ENABLE_PCL "Build the PhantomPCL plugin" OFF)
if(NOT PH_ENABLE_PCL)
    message(STATUS "PhantomPCL disabled (set PH_ENABLE_PCL=ON to build)")
    return()
endif()

if(USE_CONAN)
    conan_install(
        CONFIGS
            "tools.cmake.cmaketoolchain:extra_variables={\"WITH_RSSDK\":\"OFF\",\"WITH_RSSDK2\":\"OFF\"}"
    )
endif()

find_package(PCL CONFIG REQUIRED COMPONENTS common io)

file(GLOB INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp)
file(GLOB SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
source_group("" FILES ${SOURCES} ${INCLUDES})

add_library(PhantomPCL SHARED ${SOURCES} ${INCLUDES})

target_include_directories(PhantomPCL PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

target_link_libraries(PhantomPCL PRIVATE PhEngine)

if(TARGET pcl::pcl)
    target_link_libraries(PhantomPCL PRIVATE pcl::pcl)
elseif(TARGET PCL::PCL)
    target_link_libraries(PhantomPCL PRIVATE PCL::PCL)
else()
    target_include_directories(PhantomPCL PRIVATE ${PCL_INCLUDE_DIRS})
    target_link_libraries(PhantomPCL PRIVATE ${PCL_LIBRARIES})
    target_compile_definitions(PhantomPCL PRIVATE ${PCL_DEFINITIONS})
endif()

set_target_properties(PhantomPCL PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_PLUGIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_PLUGIN_DIR}"
)

if(ENABLE_TESTING)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/test)
endif()
