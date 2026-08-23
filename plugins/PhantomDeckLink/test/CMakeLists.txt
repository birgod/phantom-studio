add_executable(PhantomDeckLinkTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomDeckLinkTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhDeckLinkApi.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhDeckLinkCapture.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhDeckLinkCaptures.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhDeckLinkInputResource.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhDeckLinkOutputResource.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhDeckLinkOutputTarget.cpp
)

target_include_directories(PhantomDeckLinkTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
)

target_link_libraries(PhantomDeckLinkTest PRIVATE
    PhEngine
    ${DECKLINK_LIBS}
    libyuv::libyuv
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhantomDeckLinkTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Talks to real hardware when it is present.
ph_gtest_discover_tests(PhantomDeckLinkTest PROPERTIES RUN_SERIAL TRUE)
