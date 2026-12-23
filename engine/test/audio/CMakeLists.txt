add_executable(PhAudioChainTest ${CMAKE_CURRENT_SOURCE_DIR}/PhAudioChainTest.cpp)

target_link_libraries(PhAudioChainTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhAudioChainTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhAudioChainTest)

add_executable(PhAudioSpatializerTest ${CMAKE_CURRENT_SOURCE_DIR}/PhAudioSpatializerTest.cpp)
target_link_libraries(PhAudioSpatializerTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhAudioSpatializerTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhAudioSpatializerTest)

add_executable(PhAudioLooperTest ${CMAKE_CURRENT_SOURCE_DIR}/PhAudioLooperTest.cpp)
target_link_libraries(PhAudioLooperTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhAudioLooperTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhAudioLooperTest)

add_executable(PhAudioNativeProcessorTest ${CMAKE_CURRENT_SOURCE_DIR}/PhAudioNativeProcessorTest.cpp)
target_link_libraries(PhAudioNativeProcessorTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhAudioNativeProcessorTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhAudioNativeProcessorTest)

add_executable(PhSignalExpressionTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSignalExpressionTest.cpp)
target_link_libraries(PhSignalExpressionTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhSignalExpressionTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhSignalExpressionTest)

add_executable(PhAudioBackendTest ${CMAKE_CURRENT_SOURCE_DIR}/PhAudioBackendTest.cpp)
target_link_libraries(PhAudioBackendTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhAudioBackendTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhAudioBackendTest)

add_executable(PhMiniaudioBackendTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMiniaudioBackendTest.cpp)
target_link_libraries(PhMiniaudioBackendTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhMiniaudioBackendTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhMiniaudioBackendTest)

add_executable(PhAudioInputBridgeTest ${CMAKE_CURRENT_SOURCE_DIR}/PhAudioInputBridgeTest.cpp)
target_link_libraries(PhAudioInputBridgeTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhAudioInputBridgeTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhAudioInputBridgeTest)

add_executable(PhAudioBusTest ${CMAKE_CURRENT_SOURCE_DIR}/PhAudioBusTest.cpp)
target_link_libraries(PhAudioBusTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhAudioBusTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhAudioBusTest)

add_executable(PhPlaybackSyncTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPlaybackSyncTest.cpp)
target_link_libraries(PhPlaybackSyncTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhPlaybackSyncTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhPlaybackSyncTest)

add_executable(PhResampleTest ${CMAKE_CURRENT_SOURCE_DIR}/PhResampleTest.cpp)
target_link_libraries(PhResampleTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhResampleTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhResampleTest)

add_executable(PhSpeechSegmenterTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSpeechSegmenterTest.cpp)
target_link_libraries(PhSpeechSegmenterTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhSpeechSegmenterTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhSpeechSegmenterTest)

add_executable(PhAudioCodecTest ${CMAKE_CURRENT_SOURCE_DIR}/PhAudioCodecTest.cpp)
target_link_libraries(PhAudioCodecTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhAudioCodecTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhAudioCodecTest)

add_executable(PhLtcTest ${CMAKE_CURRENT_SOURCE_DIR}/PhLtcTest.cpp)
target_link_libraries(PhLtcTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_compile_definitions(PhLtcTest PRIVATE
    PH_LTC_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/data")
set_target_properties(PhLtcTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhLtcTest)

add_executable(PhLtcDeviceTest ${CMAKE_CURRENT_SOURCE_DIR}/PhLtcDeviceTest.cpp)
target_link_libraries(PhLtcDeviceTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhLtcDeviceTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhLtcDeviceTest)

add_executable(PhAudioPluginTest ${CMAKE_CURRENT_SOURCE_DIR}/PhAudioPluginTest.cpp)
target_link_libraries(PhAudioPluginTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhAudioPluginTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhAudioPluginTest)
