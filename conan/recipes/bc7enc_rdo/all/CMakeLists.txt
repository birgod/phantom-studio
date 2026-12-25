cmake_minimum_required(VERSION 3.15)
project(bc7enc_rdo CXX)

# LIBRARY_SRC_DIR is the unpacked source; this file sits above it.
add_library(bc7enc_rdo STATIC 
    ${LIBRARY_SRC_DIR}/bc7enc.cpp
    ${LIBRARY_SRC_DIR}/rgbcx.cpp)
set_target_properties(bc7enc_rdo PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    PUBLIC_HEADER "${LIBRARY_SRC_DIR}/bc7enc.h;${LIBRARY_SRC_DIR}/rgbcx.h")

include(GNUInstallDirs)
install(TARGETS bc7enc_rdo
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    PUBLIC_HEADER DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
