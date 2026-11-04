add_executable(PhDepthCameraTest ${CMAKE_CURRENT_SOURCE_DIR}/PhDepthCameraTest.cpp)

target_link_libraries(PhDepthCameraTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhDepthCameraTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhDepthCameraTest)
