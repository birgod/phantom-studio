add_executable(PhKinematicsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhKinematicsTest.cpp)

target_link_libraries(PhKinematicsTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhKinematicsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhKinematicsTest)

add_executable(PhSwingTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSwingTest.cpp)

target_link_libraries(PhSwingTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSwingTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSwingTest)

add_executable(PhHumanoidTest ${CMAKE_CURRENT_SOURCE_DIR}/PhHumanoidTest.cpp)

target_link_libraries(PhHumanoidTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhHumanoidTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhHumanoidTest)

add_executable(PhCrowdWalkTest ${CMAKE_CURRENT_SOURCE_DIR}/PhCrowdWalkTest.cpp)

target_link_libraries(PhCrowdWalkTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhCrowdWalkTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhCrowdWalkTest)

add_executable(PhMotionCaptureTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMotionCaptureTest.cpp)

target_link_libraries(PhMotionCaptureTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhMotionCaptureTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhMotionCaptureTest)

add_executable(PhFootPlacementTest ${CMAKE_CURRENT_SOURCE_DIR}/PhFootPlacementTest.cpp)

target_link_libraries(PhFootPlacementTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhFootPlacementTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhFootPlacementTest)

add_executable(PhFullBodyIkTest ${CMAKE_CURRENT_SOURCE_DIR}/PhFullBodyIkTest.cpp)

target_link_libraries(PhFullBodyIkTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhFullBodyIkTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhFullBodyIkTest)

add_executable(PhLegOdometryTest ${CMAKE_CURRENT_SOURCE_DIR}/PhLegOdometryTest.cpp)

target_link_libraries(PhLegOdometryTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhLegOdometryTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhLegOdometryTest)
