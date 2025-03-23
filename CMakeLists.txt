cmake_minimum_required(VERSION 3.16)

project(Phantra VERSION 0.0.1 LANGUAGES C CXX)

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

# Conan
find_program(CONAN_CMD conan)

set(CONAN_INSTALL_ARGS --build=missing -g CMakeDeps)

if(NOT ${USE_SYSTEM_QT})
  list(APPEND CONAN_INSTALL_ARGS --requires=qt/6.8.2)
  list(APPEND CONAN_INSTALL_ARGS -o qt*:shared=True)
endif()

list(APPEND CONAN_INSTALL_ARGS --requires=bgfx/cci.20230216)

execute_process(
  COMMAND ${CONAN_CMD} install ${CONAN_INSTALL_ARGS}
  WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
  RESULT_VARIABLE CONAN_RESULT
)

# Find packages
find_package(Qt6 6.8 COMPONENTS Widgets ShaderTools REQUIRED)
find_package(bgfx REQUIRED CONFIG)

file(GLOB INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp)
file(GLOB SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
file(GLOB SHADERS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/*[.vert|.frag])

source_group("" FILES ${SOURCES} ${INCLUDES} ${SHADERS})

qt6_add_executable(Pahntra ${SOURCES} ${INCLUDES} ${SHADERS})

qt6_add_shaders(Pahntra "shaders"
    PREFIX "/"
    FILES "shaders/texture.vert" "shaders/texture.frag"
)

target_include_directories(Pahntra PRIVATE ${Qt6Gui_PRIVATE_INCLUDE_DIRS})
target_include_directories(Pahntra PRIVATE ${Qt6Widgets_INCLUDE_DIRS})
target_include_directories(Pahntra PRIVATE ${bgfx_INCLUDE_DIRS})

target_link_libraries(Pahntra PRIVATE Qt6::GuiPrivate Qt6::Widgets Qt6::ShaderTools)
target_link_libraries(Pahntra PRIVATE bgfx::bgfx)
