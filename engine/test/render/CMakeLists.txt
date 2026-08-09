add_executable(PhLighting3dTest ${CMAKE_CURRENT_SOURCE_DIR}/PhLighting3dTest.cpp)

target_link_libraries(PhLighting3dTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhLighting3dTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhLighting3dTest)

