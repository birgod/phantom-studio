cmake_minimum_required(VERSION 3.15)
project(urg_library C)

# The library's own build is a Makefile and a set of Visual Studio solutions, and
# it builds the C++ wrapper too, which nothing here uses. URG_SRC_DIR is the
# unpacked source (current/); this file sits above it. urg_serial.c and
# urg_serial_utils.c pull in their platform's file with #include.
add_library(urg_c STATIC
    ${URG_SRC_DIR}/src/urg_connection.c
    ${URG_SRC_DIR}/src/urg_debug.c
    ${URG_SRC_DIR}/src/urg_ring_buffer.c
    ${URG_SRC_DIR}/src/urg_sensor.c
    ${URG_SRC_DIR}/src/urg_serial.c
    ${URG_SRC_DIR}/src/urg_serial_utils.c
    ${URG_SRC_DIR}/src/urg_tcpclient.c
    ${URG_SRC_DIR}/src/urg_utils.c)
target_include_directories(urg_c PUBLIC ${URG_SRC_DIR}/include/c)
set_target_properties(urg_c PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)

include(GNUInstallDirs)
install(TARGETS urg_c
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(DIRECTORY ${URG_SRC_DIR}/include/c/
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/urg_c
    FILES_MATCHING PATTERN "*.h")
