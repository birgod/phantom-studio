cmake_minimum_required(VERSION 3.15)
project(libunibreak C)

# As its Makefile.am lists them; the other C files are included by these.
# LIBUNIBREAK_SRC_DIR is the unpacked source; this file sits above it.
set(CMAKE_C_STANDARD 99)
set(src ${LIBUNIBREAK_SRC_DIR}/src)
add_library(unibreak STATIC
    ${src}/unibreakbase.c
    ${src}/unibreakdef.c
    ${src}/linebreak.c
    ${src}/linebreakdata.c
    ${src}/linebreakdef.c
    ${src}/eastasianwidthdef.c
    ${src}/emojidef.c
    ${src}/graphemebreak.c
    ${src}/wordbreak.c)
target_include_directories(unibreak PRIVATE ${src})

include(GNUInstallDirs)
install(TARGETS unibreak ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(FILES
    ${src}/unibreakbase.h
    ${src}/linebreak.h
    ${src}/graphemebreak.h
    ${src}/wordbreak.h
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
