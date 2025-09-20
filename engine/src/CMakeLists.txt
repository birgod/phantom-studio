find_package(SDL3 REQUIRED CONFIG)

add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/core)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/graphics)

file(GLOB INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/*.hpp)
file(GLOB SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)

source_group("" FILES ${SOURCES} ${INCLUDES})

add_library(PhEngine STATIC ${SOURCES} ${INCLUDES})

target_include_directories(PhEngine
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<INSTALL_INTERFACE:include>
)

target_compile_features(PhEngine PUBLIC cxx_std_20)

target_link_libraries(PhEngine PUBLIC PhCore PhGraphics)
