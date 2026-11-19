cmake_minimum_required(VERSION 3.27)

project(PhantomDeckLink CXX)

list(APPEND CMAKE_MODULE_PATH ${CMAKE_CURRENT_SOURCE_DIR}/cmake)

ph_plugin_begin(DeckLink)

find_package(libyuv REQUIRED CONFIG)
find_package(DeckLink)

if(NOT DECKLINK_FOUND)
    message(STATUS "PhantomDeckLink: SDK not found, skipping (set DECKLINK_SDK_DIR)")
    return()
endif()

ph_add_plugin(DeckLink
    LINK    ${DECKLINK_LIBS} libyuv::libyuv
    INCLUDE ${DECKLINK_INCLUDE_DIRS})
