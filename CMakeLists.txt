cmake_minimum_required(VERSION 3.16)

project(PhantomStudio VERSION 0.0.1 LANGUAGES C CXX)

option(USE_SYSTEM_QT "Use system Qt" ON)

set(QTDIR $ENV{QTDIR})

list(APPEND CMAKE_PREFIX_PATH ${CMAKE_BINARY_DIR} ${QTDIR})
list(APPEND CMAKE_MODULE_PATH ${CMAKE_BINARY_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/Modules)
set(CMAKE_INCLUDE_CURRENT_DIR ON)

# Conan
find_program(CONAN_CMD conan)

set(CONAN_INSTALL_ARGS --build=missing -g CMakeDeps -s compiler.cppstd=20)

if(NOT ${USE_SYSTEM_QT})
  list(APPEND CONAN_INSTALL_ARGS --requires=qt/6.8.3)
  list(APPEND CONAN_INSTALL_ARGS -o qt*:shared=True)
endif()

#list(APPEND CONAN_INSTALL_ARGS --requires=bgfx/cci.20230216)
list(APPEND CONAN_INSTALL_ARGS --requires=eigen/3.4.0)
list(APPEND CONAN_INSTALL_ARGS --requires=onetbb/2022.2.0)
list(APPEND CONAN_INSTALL_ARGS --requires=stb/cci.20240531)
list(APPEND CONAN_INSTALL_ARGS --requires=sdl/3.2.20)
list(APPEND CONAN_INSTALL_ARGS -o sdl*:pulseaudio=False)
list(APPEND CONAN_INSTALL_ARGS --requires=gtest/1.17.0)

execute_process(
  COMMAND ${CONAN_CMD} install ${CONAN_INSTALL_ARGS}
  WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
  RESULT_VARIABLE CONAN_RESULT
)

add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/3rdparty)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/engine)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/editor)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/plugins)
