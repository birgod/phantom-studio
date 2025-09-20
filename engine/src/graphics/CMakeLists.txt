file(GLOB INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/*.hpp)
file(GLOB SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)
source_group("" FILES ${SOURCES} ${INCLUDES})

# PhGraphics as static library
add_library(PhGraphics STATIC ${SOURCES} ${INCLUDES})

target_include_directories(PhGraphics
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<INSTALL_INTERFACE:include>
)

# Dependencies
target_link_libraries(PhGraphics
    PUBLIC
        PhCore
    PRIVATE
        bgfx
        SDL3::SDL3
)

target_compile_features(PhGraphics PUBLIC cxx_std_20)

# DLL build definition (PhGraphicsはPhEngine DLLの一部になる)
target_compile_definitions(PhGraphics
    PRIVATE
        PH_ENGINE_BUILD_DLL
)

# Position Independent Code (DLLに静的リンクされるため必要)
if(NOT WIN32)
    set_property(TARGET PhGraphics PROPERTY POSITION_INDEPENDENT_CODE ON)
endif()
