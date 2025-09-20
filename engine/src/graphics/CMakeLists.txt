file(GLOB INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/*.hpp)
file(GLOB SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)

source_group("" FILES ${SOURCES} ${INCLUDES})

add_library(PhGraphics STATIC ${SOURCES} ${INCLUDES})

target_include_directories(PhGraphics
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<INSTALL_INTERFACE:include>
)

target_link_libraries(PhGraphics PUBLIC PhCore)
target_link_libraries(PhGraphics PRIVATE bgfx SDL3::SDL3)

target_compile_features(PhGraphics PUBLIC cxx_std_20)
