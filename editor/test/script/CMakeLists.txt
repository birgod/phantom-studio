# Also the language server its client talks to, so with a main of its own.
add_executable(PhLspClientTest ${CMAKE_CURRENT_SOURCE_DIR}/PhLspClientTest.cpp)

target_link_libraries(PhLspClientTest PRIVATE
    PhEditor PhEngine Qt6::Core GTest::gtest)

set_target_properties(PhLspClientTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhLspClientTest)

add_executable(PhCodeHighlighterTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhCodeHighlighterTest.cpp)

target_link_libraries(PhCodeHighlighterTest PRIVATE
    PhEditor PhEngine Qt6::Core GTest::gtest GTest::gtest_main)

set_target_properties(PhCodeHighlighterTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhCodeHighlighterTest)
