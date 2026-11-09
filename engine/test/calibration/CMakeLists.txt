add_executable(PhCalibrationTest ${CMAKE_CURRENT_SOURCE_DIR}/PhCalibrationTest.cpp)

target_link_libraries(PhCalibrationTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhCalibrationTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhCalibrationTest)

add_executable(PhLensTableTest ${CMAKE_CURRENT_SOURCE_DIR}/PhLensTableTest.cpp)

target_link_libraries(PhLensTableTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhLensTableTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhLensTableTest)

add_executable(PhCalibrationSolveTest ${CMAKE_CURRENT_SOURCE_DIR}/PhCalibrationSolveTest.cpp)

target_link_libraries(PhCalibrationSolveTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhCalibrationSolveTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhCalibrationSolveTest)

add_executable(PhDelayMeasureTest ${CMAKE_CURRENT_SOURCE_DIR}/PhDelayMeasureTest.cpp)

target_link_libraries(PhDelayMeasureTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhDelayMeasureTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhDelayMeasureTest)

add_executable(PhStructuredLightTest ${CMAKE_CURRENT_SOURCE_DIR}/PhStructuredLightTest.cpp)

target_link_libraries(PhStructuredLightTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhStructuredLightTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhStructuredLightTest)

add_executable(PhCameraRigTest ${CMAKE_CURRENT_SOURCE_DIR}/PhCameraRigTest.cpp)

target_link_libraries(PhCameraRigTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhCameraRigTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhCameraRigTest)

add_executable(PhScanReconstructionTest ${CMAKE_CURRENT_SOURCE_DIR}/PhScanReconstructionTest.cpp)

target_link_libraries(PhScanReconstructionTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhScanReconstructionTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhScanReconstructionTest)

add_executable(PhProjectorColorTest ${CMAKE_CURRENT_SOURCE_DIR}/PhProjectorColorTest.cpp)

target_link_libraries(PhProjectorColorTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhProjectorColorTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhProjectorColorTest)
