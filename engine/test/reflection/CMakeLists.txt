add_executable(PhReflectionCoverageTest ${CMAKE_CURRENT_SOURCE_DIR}/PhReflectionCoverageTest.cpp)

target_link_libraries(PhReflectionCoverageTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhReflectionCoverageTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhReflectionCoverageTest)
