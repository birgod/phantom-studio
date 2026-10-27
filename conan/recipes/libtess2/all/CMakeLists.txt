cmake_minimum_required(VERSION 3.15)
project(libtess2 C)

# libtess2 builds with premake or Bazel, neither of which is here. The library
# is Source/*.c and one public header. LIBTESS2_SRC_DIR is the unpacked source;
# this file sits above it.
file(GLOB LIBTESS2_SOURCES ${LIBTESS2_SRC_DIR}/Source/*.c)
add_library(tess2 STATIC ${LIBTESS2_SOURCES})
target_include_directories(tess2 PRIVATE ${LIBTESS2_SRC_DIR}/Include)
set_target_properties(tess2 PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    PUBLIC_HEADER ${LIBTESS2_SRC_DIR}/Include/tesselator.h)

include(GNUInstallDirs)
install(TARGETS tess2
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    PUBLIC_HEADER DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
