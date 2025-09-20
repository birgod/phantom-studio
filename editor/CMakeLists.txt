
# Find packages
find_package(Qt6 6.8 COMPONENTS Widgets Quick QuickWidgets ShaderTools REQUIRED)

add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/src)

file(GLOB INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp)
file(GLOB SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
file(GLOB QML_FILES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.qml)
file(GLOB SHADERS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/*[.vert|.frag])

source_group("" FILES ${SOURCES} ${INCLUDES} ${QML_FILES} ${SHADERS})

qt6_standard_project_setup(REQUIRES 6.9)

qt6_add_executable(PhantomStudio ${SOURCES} ${INCLUDES} ${SHADERS})

qt6_add_qml_module(PhantomStudio
    URI Phantom
    VERSION 1.0
    QML_FILES
        src/Main.qml
)

qt_add_resources(PhantomStudio "qml"
    PREFIX "/"
    FILES src/App.qml
)

qt6_add_shaders(PhantomStudio "shaders"
    PREFIX "/"
    FILES "shaders/texture.vert" "shaders/texture.frag"
)

target_include_directories(PhantomStudio PRIVATE ${Qt6Gui_PRIVATE_INCLUDE_DIRS})
target_include_directories(PhantomStudio PRIVATE ${Qt6Widgets_INCLUDE_DIRS})

target_link_libraries(PhantomStudio PRIVATE Qt6::GuiPrivate Qt6::Widgets Qt6::ShaderTools Qt6::Quick Qt6::QuickWidgets)
target_link_libraries(PhantomStudio PRIVATE PhEngine)
target_link_libraries(PhantomStudio PRIVATE bgfx)
target_link_libraries(PhantomStudio PRIVATE qtadvanceddocking-qt6)

set_target_properties(PhantomStudio PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    AUTOMOC ON
    AUTOUIC ON
    AUTORCC ON
    OSX_DEPLOYMENT_TARGET "11.0"
)
