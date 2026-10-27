add_executable(PhInputTest ${CMAKE_CURRENT_SOURCE_DIR}/PhInputTest.cpp)

target_link_libraries(PhInputTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhInputTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhInputTest)
