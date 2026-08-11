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
