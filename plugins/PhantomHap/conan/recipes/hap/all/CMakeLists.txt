cmake_minimum_required(VERSION 3.15)
project(hap C)

# hap ships two source files and no build of its own. HAP_SRC_DIR is the
# unpacked source; this file sits above it.
find_package(Snappy CONFIG REQUIRED)

add_library(hap ${HAP_SRC_DIR}/source/hap.c)
target_include_directories(hap PUBLIC ${HAP_SRC_DIR}/source)
target_link_libraries(hap PRIVATE Snappy::snappy)
set_target_properties(hap PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    PUBLIC_HEADER ${HAP_SRC_DIR}/source/hap.h)
if(WIN32 AND BUILD_SHARED_LIBS)
    set_target_properties(hap PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)
endif()

include(GNUInstallDirs)
install(TARGETS hap
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    PUBLIC_HEADER DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
