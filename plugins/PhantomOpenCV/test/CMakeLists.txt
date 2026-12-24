add_executable(PhantomOpenCVTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomOpenCVTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhCvBackgroundTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhCvCalibrationTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhCvCameraRigTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhCvFacesTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhCvMarkersTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhCvOpticalFlowTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhCvBoxTrackingTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhCvFaces.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhCvCodes.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhCvMarkers.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhCvOpticalFlow.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhCvBoxTracking.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhCvCalibration.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhCvImage.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhCvSensor.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhCvBackgroundNode.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhCvBlobsNode.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhCvCannyNode.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhCvCodeImageNodes.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhCvCodesNode.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhCvColorMaskNode.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhCvCornersNode.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhCvDepthMaskNode.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhCvGaussianBlurNode.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhCvMarkersNode.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhCvThresholdNode.cpp
)

target_include_directories(PhantomOpenCVTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
)

# Where the package's Haar cascades are, for the test that has no bundle.
target_compile_definitions(PhantomOpenCVTest PRIVATE
    PH_OPENCV_HAAR_DIR="${PH_OPENCV_HAAR_DIR}")

target_link_libraries(PhantomOpenCVTest PRIVATE
    PhEngine
    opencv::opencv
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhantomOpenCVTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module: a
# Windows DLL exports nothing it does not declare, and the plugin declares
# nothing. This keeps the test from passing against a stale module.
add_dependencies(PhantomOpenCVTest PhantomOpenCV)

ph_gtest_discover_tests(PhantomOpenCVTest)
