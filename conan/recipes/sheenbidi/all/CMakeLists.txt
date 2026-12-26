cmake_minimum_required(VERSION 3.15)
project(sheenbidi C)

# Source/SheenBidi.c is all of the library in one file. SHEENBIDI_SRC_DIR is the
# unpacked source; this file sits above it.
add_library(SheenBidi STATIC ${SHEENBIDI_SRC_DIR}/Source/SheenBidi.c)
target_compile_definitions(SheenBidi PRIVATE SB_CONFIG_UNITY)
target_include_directories(SheenBidi PRIVATE
    ${SHEENBIDI_SRC_DIR}/Headers ${SHEENBIDI_SRC_DIR}/Source)

include(GNUInstallDirs)
install(TARGETS SheenBidi ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(DIRECTORY ${SHEENBIDI_SRC_DIR}/Headers/
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
