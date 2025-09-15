cmake_minimum_required(VERSION 3.16)

project(PhantomStudio VERSION 0.0.1 LANGUAGES C CXX)

option(USE_SYSTEM_QT "Use system Qt" ON)

set(QTDIR $ENV{QTDIR})

list(APPEND CMAKE_PREFIX_PATH ${CMAKE_BINARY_DIR} ${QTDIR})
list(APPEND CMAKE_MODULE_PATH ${CMAKE_BINARY_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/Modules)
set(CMAKE_INCLUDE_CURRENT_DIR ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTORCC ON)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0")

set(BGFX_OPENGL_VERSION 46)
set(BGFX_WITH_WAYLAND ON)
set(BGFX_CONFIG_MULTITHREADED OFF)

# Conan
find_program(CONAN_CMD conan)

set(CONAN_INSTALL_ARGS --build=missing -g CMakeDeps -s compiler.cppstd=${CMAKE_CXX_STANDARD})

if(NOT ${USE_SYSTEM_QT})
  list(APPEND CONAN_INSTALL_ARGS --requires=qt/6.8.2)
  list(APPEND CONAN_INSTALL_ARGS -o qt*:shared=True)
endif()

#list(APPEND CONAN_INSTALL_ARGS --requires=bgfx/cci.20230216)
list(APPEND CONAN_INSTALL_ARGS --requires=gtest/1.17.0)

execute_process(
  COMMAND ${CONAN_CMD} install ${CONAN_INSTALL_ARGS}
  WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
  RESULT_VARIABLE CONAN_RESULT
)

# Find packages
find_package(Qt6 6.8 COMPONENTS Widgets Quick QuickWidgets ShaderTools REQUIRED)
#find_package(bgfx REQUIRED CONFIG)

set(QT_VERSION_MAJOR 6)
set(BUILD_EXAMPLES OFF CACHE BOOL "Disable QtADS option" FORCE)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/bgfx.cmake)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/Qt-Advanced-Docking-System)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/src/core)

enable_testing()
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/tests)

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
#target_include_directories(Pahntra PRIVATE ${bgfx_INCLUDE_DIRS})

target_link_libraries(PhantomStudio PRIVATE Qt6::GuiPrivate Qt6::Widgets Qt6::ShaderTools Qt6::Quick Qt6::QuickWidgets Qt6::Qml)
target_link_libraries(PhantomStudio PRIVATE PhCore)
target_link_libraries(PhantomStudio PRIVATE bgfx bx)
target_link_libraries(PhantomStudio PRIVATE qtadvanceddocking-qt6)
