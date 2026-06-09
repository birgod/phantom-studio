find_package(Qt6 6.8 COMPONENTS Widgets Quick QuickWidgets Svg REQUIRED)

file(GLOB INCLUDES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp)
file(GLOB SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)

source_group("" FILES ${SOURCES} ${INCLUDES})

qt6_add_executable(PhantomStudio ${SOURCES} ${INCLUDES})

target_compile_definitions(PhantomStudio PRIVATE PH_ENGINE_USE_DLL PH_EDITOR_USE_DLL)

target_link_libraries(PhantomStudio PRIVATE PhEditor)

set_target_properties(PhantomStudio PROPERTIES
    AUTOMOC ON
    OSX_DEPLOYMENT_TARGET "11.0"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)
