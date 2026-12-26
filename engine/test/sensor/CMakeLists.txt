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

add_executable(PhPictureRecordingTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPictureRecordingTest.cpp)

target_link_libraries(PhPictureRecordingTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhPictureRecordingTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhPictureRecordingTest)

add_executable(PhGraphValuesTest ${CMAKE_CURRENT_SOURCE_DIR}/PhGraphValuesTest.cpp)

target_link_libraries(PhGraphValuesTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhGraphValuesTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhGraphValuesTest)

add_executable(PhSensorLooperTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSensorLooperTest.cpp)

target_link_libraries(PhSensorLooperTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSensorLooperTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSensorLooperTest)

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
if(APPLE)
    # Its windows are AppKit's: the test is compiled as Objective-C++.
    set_source_files_properties(
        ${CMAKE_CURRENT_SOURCE_DIR}/PhScreenCaptureTest.cpp
        PROPERTIES COMPILE_OPTIONS "-xobjective-c++;-fobjc-arc")
    target_link_libraries(PhScreenCaptureTest PRIVATE
        "-framework AppKit"
        "-framework ColorSync"
        "-framework QuartzCore"
    )
endif()

set_target_properties(PhScreenCaptureTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# One at a time: on Windows and macOS they open real windows, some of the same
# title, and find them by it, so side by side one would capture another's.
ph_gtest_discover_tests(PhScreenCaptureTest PROPERTIES
    RESOURCE_LOCK screen_capture)
