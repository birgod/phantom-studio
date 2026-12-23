add_executable(PhSensorTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSensorTest.cpp)

target_link_libraries(PhSensorTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSensorTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSensorTest)

add_executable(PhTrackingTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTrackingTest.cpp)

target_link_libraries(PhTrackingTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhTrackingTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhTrackingTest)

add_executable(PhSensorRecordingTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSensorRecordingTest.cpp)

target_link_libraries(PhSensorRecordingTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSensorRecordingTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSensorRecordingTest)

add_executable(PhTimecodeNodesTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTimecodeNodesTest.cpp)

target_link_libraries(PhTimecodeNodesTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhTimecodeNodesTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhTimecodeNodesTest)

# On Linux with a desktop of its own to capture (PhFakeDesktop).
add_executable(PhScreenCaptureTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhScreenCaptureTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhFakeDesktop.cpp
)

target_link_libraries(PhScreenCaptureTest PRIVATE
    PhEngine GTest::gtest GTest::gtest_main
    $<$<PLATFORM_ID:Linux>:PkgConfig::PH_DBUS>
    $<$<PLATFORM_ID:Linux>:PipeWire::Headers>
    $<$<PLATFORM_ID:Linux>:${CMAKE_DL_LIBS}>
)

set_target_properties(PhScreenCaptureTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhScreenCaptureTest)
