cmake_minimum_required(VERSION 3.16)

project(PhantomLightGBM)

option(PH_ENABLE_LIGHTGBM "Build the PhantomLightGBM plugin" OFF)
if(NOT PH_ENABLE_LIGHTGBM)
    message(STATUS "PhantomLightGBM disabled (set PH_ENABLE_LIGHTGBM=ON to build)")
    return()
endif()

if(USE_CONAN)
    # LightGBM 4.6.0 passes runtime format strings to fmt::format_to_n; fmt's
    # consteval format-string check (fmt >= 10) rejects that under gcc/C++20.
    # Define FMT_CONSTEVAL to empty so fmt's format-string ctor is not consteval.
    conan_install(CONFIGS "tools.build:cxxflags=['-DFMT_CONSTEVAL=']")
endif()

find_package(LightGBM CONFIG REQUIRED)

file(GLOB INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp)
file(GLOB SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
source_group("" FILES ${SOURCES} ${INCLUDES})

add_library(PhantomLightGBM SHARED ${SOURCES} ${INCLUDES})

# Engine headers (PhMlBackend, PhTensor, ...) come transitively from PhEngine.
target_link_libraries(PhantomLightGBM PRIVATE PhEngine LightGBM::LightGBM)

set_target_properties(PhantomLightGBM PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_PLUGIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_PLUGIN_DIR}"
)

if(ENABLE_TESTING)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/test)
endif()
