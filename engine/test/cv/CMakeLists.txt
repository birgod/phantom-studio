add_executable(PhPoseEstimationTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPoseEstimationTest.cpp)

target_link_libraries(PhPoseEstimationTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhPoseEstimationTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhPoseEstimationTest)

add_executable(PhUndistortTest ${CMAKE_CURRENT_SOURCE_DIR}/PhUndistortTest.cpp)

target_link_libraries(PhUndistortTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhUndistortTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhUndistortTest)

add_executable(PhObjectTrackingTest ${CMAKE_CURRENT_SOURCE_DIR}/PhObjectTrackingTest.cpp)

target_link_libraries(PhObjectTrackingTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhObjectTrackingTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhObjectTrackingTest)

add_executable(PhPointCloudTrackingTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPointCloudTrackingTest.cpp)

target_link_libraries(PhPointCloudTrackingTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhPointCloudTrackingTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhPointCloudTrackingTest)

add_executable(PhFaceTest ${CMAKE_CURRENT_SOURCE_DIR}/PhFaceTest.cpp)

target_link_libraries(PhFaceTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhFaceTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhFaceTest)

add_executable(PhMattingTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMattingTest.cpp)

target_link_libraries(PhMattingTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhMattingTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhMattingTest)

add_executable(PhTwoViewNodesTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTwoViewNodesTest.cpp)

target_link_libraries(PhTwoViewNodesTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhTwoViewNodesTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhTwoViewNodesTest)

add_executable(PhOpticalFlowTest ${CMAKE_CURRENT_SOURCE_DIR}/PhOpticalFlowTest.cpp)

target_link_libraries(PhOpticalFlowTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhOpticalFlowTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhOpticalFlowTest)

add_executable(PhPictureMeasureTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPictureMeasureTest.cpp)

target_link_libraries(PhPictureMeasureTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhPictureMeasureTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhPictureMeasureTest)

add_executable(PhBoxTrackingTest ${CMAKE_CURRENT_SOURCE_DIR}/PhBoxTrackingTest.cpp)

target_link_libraries(PhBoxTrackingTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhBoxTrackingTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhBoxTrackingTest)

add_executable(PhObjectDetectionTest ${CMAKE_CURRENT_SOURCE_DIR}/PhObjectDetectionTest.cpp)

target_link_libraries(PhObjectDetectionTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhObjectDetectionTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhObjectDetectionTest)

add_executable(PhDetectionTrackingTest ${CMAKE_CURRENT_SOURCE_DIR}/PhDetectionTrackingTest.cpp)

target_link_libraries(PhDetectionTrackingTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhDetectionTrackingTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhDetectionTrackingTest)

add_executable(PhClassNamesTest ${CMAKE_CURRENT_SOURCE_DIR}/PhClassNamesTest.cpp)

target_link_libraries(PhClassNamesTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhClassNamesTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhClassNamesTest)

add_executable(PhProcessorFormsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhProcessorFormsTest.cpp)

target_link_libraries(PhProcessorFormsTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhProcessorFormsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhProcessorFormsTest)

add_executable(PhDepthFilterTest ${CMAKE_CURRENT_SOURCE_DIR}/PhDepthFilterTest.cpp)

target_link_libraries(PhDepthFilterTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhDepthFilterTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhDepthFilterTest)

add_executable(PhSlamTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSlamTest.cpp)

target_link_libraries(PhSlamTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSlamTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSlamTest)

add_executable(PhRoomPlanesTest ${CMAKE_CURRENT_SOURCE_DIR}/PhRoomPlanesTest.cpp)
target_link_libraries(PhRoomPlanesTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhRoomPlanesTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhRoomPlanesTest)

add_executable(PhSegmentationTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSegmentationTest.cpp)
target_link_libraries(PhSegmentationTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhSegmentationTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhSegmentationTest)

add_executable(PhMapChangesTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMapChangesTest.cpp)
target_link_libraries(PhMapChangesTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhMapChangesTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhMapChangesTest)

add_executable(PhMonoDepthTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMonoDepthTest.cpp)
target_link_libraries(PhMonoDepthTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhMonoDepthTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhMonoDepthTest)

add_executable(PhStructureFromMotionTest ${CMAKE_CURRENT_SOURCE_DIR}/PhStructureFromMotionTest.cpp)
target_link_libraries(PhStructureFromMotionTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhStructureFromMotionTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhStructureFromMotionTest)

add_executable(PhPointCloudSurfaceTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPointCloudSurfaceTest.cpp)
target_link_libraries(PhPointCloudSurfaceTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhPointCloudSurfaceTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhPointCloudSurfaceTest)

add_executable(PhPixelToPlaneTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPixelToPlaneTest.cpp)

target_link_libraries(PhPixelToPlaneTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhPixelToPlaneTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhPixelToPlaneTest)

add_executable(PhPathPlanningTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPathPlanningTest.cpp)

target_link_libraries(PhPathPlanningTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhPathPlanningTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhPathPlanningTest)
