add_executable(PhPinTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPinTest.cpp)

target_link_libraries(PhPinTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhPinTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhPinTest)
