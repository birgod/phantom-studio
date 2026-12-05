add_executable(PhDatabaseTest ${CMAKE_CURRENT_SOURCE_DIR}/PhDatabaseTest.cpp)

target_link_libraries(PhDatabaseTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhDatabaseTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhDatabaseTest)
