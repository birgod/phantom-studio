add_executable(PhLidarTest ${CMAKE_CURRENT_SOURCE_DIR}/PhLidarTest.cpp)

target_link_libraries(PhLidarTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhLidarTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhLidarTest)
