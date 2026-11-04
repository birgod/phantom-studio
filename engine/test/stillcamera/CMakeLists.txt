add_executable(PhStillCameraTest ${CMAKE_CURRENT_SOURCE_DIR}/PhStillCameraTest.cpp)

target_link_libraries(PhStillCameraTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhStillCameraTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhStillCameraTest)
