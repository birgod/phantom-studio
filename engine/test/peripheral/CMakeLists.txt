add_executable(PhPeripheralTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPeripheralTest.cpp)

target_link_libraries(PhPeripheralTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhPeripheralTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhPeripheralTest)
