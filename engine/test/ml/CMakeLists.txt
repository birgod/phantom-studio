add_executable(PhMlServerTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMlServerTest.cpp)

target_link_libraries(PhMlServerTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhMlServerTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhMlServerTest)
