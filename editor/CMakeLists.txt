if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64")
    conan_install(
        ${CMAKE_CURRENT_SOURCE_DIR}/conanfile.py
        SETTINGS
            compiler.cppstd=20
            qt/*:compiler.cppstd=gnu20
        CONFIGS
            tools.system.package_manager:mode=install
            tools.system.package_manager:sudo=True
        OPTIONS
            use_system_qt=False
    )
else()
    conan_install(
        ${CMAKE_CURRENT_SOURCE_DIR}/conanfile.py
        SETTINGS
            compiler.cppstd=20
    )
endif()

# Find packages
find_package(Qt6 6.8 COMPONENTS Widgets Quick QuickWidgets REQUIRED)

file(GLOB CONAN_FILE ${CMAKE_CURRENT_SOURCE_DIR}/conanfile.py)
file(GLOB INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp)
file(GLOB SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
file(GLOB QML_FILES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.qml)

source_group("" FILES ${CONAN_FILE} ${SOURCES} ${INCLUDES} ${QML_FILES} ${SHADERS})

qt6_standard_project_setup(REQUIRES 6.8)

qt6_add_executable(PhantomStudio ${CONAN_FILE} ${SOURCES} ${INCLUDES} ${SHADERS})

qt_add_resources(PhantomStudio "qml"
    PREFIX "/"
    FILES src/App.qml
)

target_link_libraries(PhantomStudio PRIVATE Qt6::GuiPrivate Qt6::Widgets Qt6::Quick Qt6::QuickWidgets)
target_link_libraries(PhantomStudio PRIVATE PhEngine)
target_link_libraries(PhantomStudio PRIVATE bgfx)
target_link_libraries(PhantomStudio PRIVATE qtadvanceddocking-qt6)

target_compile_definitions(PhantomStudio PRIVATE PH_ENGINE_USE_DLL)

set_target_properties(PhantomStudio PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    AUTOMOC ON
    AUTOUIC ON
    AUTORCC ON
    OSX_DEPLOYMENT_TARGET "11.0"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)
