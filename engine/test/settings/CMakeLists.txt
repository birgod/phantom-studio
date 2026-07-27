add_executable(PhSettingsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSettingsTest.cpp)

target_link_libraries(PhSettingsTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSettingsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSettingsTest)
