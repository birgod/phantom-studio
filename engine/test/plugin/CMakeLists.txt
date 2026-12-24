add_executable(PhExportedAppTest ${CMAKE_CURRENT_SOURCE_DIR}/PhExportedAppTest.cpp)
target_link_libraries(PhExportedAppTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhExportedAppTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhExportedAppTest)
