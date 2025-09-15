file(GLOB INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/common/*.hpp)
file(GLOB SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/common/*.cpp)

source_group("" FILES ${SOURCES} ${INCLUDES})

add_library(PhCore STATIC ${SOURCES} ${INCLUDES})

target_include_directories(PhCore
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/common>
        $<INSTALL_INTERFACE:include>
)

target_compile_features(PhCore PUBLIC cxx_std_20)
