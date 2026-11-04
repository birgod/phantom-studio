add_executable(PhCalibrationTest ${CMAKE_CURRENT_SOURCE_DIR}/PhCalibrationTest.cpp)

target_link_libraries(PhCalibrationTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhCalibrationTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhCalibrationTest)
