cmake_minimum_required(VERSION 3.15)
project(convection-kernels CXX)

# LIBRARY_SRC_DIR is the unpacked source; this file sits above it.
add_library(convection-kernels STATIC 
    ${LIBRARY_SRC_DIR}/ConvectionKernels_API.cpp
    ${LIBRARY_SRC_DIR}/ConvectionKernels_BC67.cpp
    ${LIBRARY_SRC_DIR}/ConvectionKernels_BC6H_IO.cpp
    ${LIBRARY_SRC_DIR}/ConvectionKernels_BC7_PrioData.cpp
    ${LIBRARY_SRC_DIR}/ConvectionKernels_BCCommon.cpp
    ${LIBRARY_SRC_DIR}/ConvectionKernels_ETC.cpp
    ${LIBRARY_SRC_DIR}/ConvectionKernels_IndexSelector.cpp
    ${LIBRARY_SRC_DIR}/ConvectionKernels_S3TC.cpp
    ${LIBRARY_SRC_DIR}/ConvectionKernels_Util.cpp)
set_target_properties(convection-kernels PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    PUBLIC_HEADER "${LIBRARY_SRC_DIR}/ConvectionKernels.h")

include(GNUInstallDirs)
install(TARGETS convection-kernels
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    PUBLIC_HEADER DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
