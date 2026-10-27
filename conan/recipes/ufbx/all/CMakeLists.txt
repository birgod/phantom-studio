cmake_minimum_required(VERSION 3.15)
project(ufbx C)

# ufbx is one source file and one header with no build of its own.
# UFBX_SRC_DIR is the unpacked source; this file sits above it.
add_library(ufbx STATIC ${UFBX_SRC_DIR}/ufbx.c)
set_target_properties(ufbx PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    PUBLIC_HEADER ${UFBX_SRC_DIR}/ufbx.h)

include(GNUInstallDirs)
install(TARGETS ufbx
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    PUBLIC_HEADER DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
