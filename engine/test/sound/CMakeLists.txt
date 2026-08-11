add_executable(PhSoundBackendTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSoundBackendTest.cpp)
add_executable(PhSoundInputBridgeTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSoundInputBridgeTest.cpp)

target_link_libraries(PhSoundBackendTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhSoundInputBridgeTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSoundBackendTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhSoundInputBridgeTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSoundBackendTest)
ph_gtest_discover_tests(PhSoundInputBridgeTest)
