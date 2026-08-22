add_executable(PhRfidTest ${CMAKE_CURRENT_SOURCE_DIR}/PhRfidTest.cpp)

target_link_libraries(PhRfidTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhRfidTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhRfidTest)
