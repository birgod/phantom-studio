add_executable(PhMcpServerTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMcpServerTest.cpp)

target_link_libraries(PhMcpServerTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhMcpServerTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhMcpServerTest)
