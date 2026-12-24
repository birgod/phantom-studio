add_executable(PhSerialTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSerialTest.cpp)

target_link_libraries(PhSerialTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSerialTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSerialTest)

add_executable(PhSerialValuesTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSerialValuesTest.cpp)

target_link_libraries(PhSerialValuesTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSerialValuesTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSerialValuesTest)

add_executable(PhSerialImuTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSerialImuTest.cpp)

target_link_libraries(PhSerialImuTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSerialImuTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSerialImuTest)

add_executable(PhHidDeviceTest ${CMAKE_CURRENT_SOURCE_DIR}/PhHidDeviceTest.cpp)

target_link_libraries(PhHidDeviceTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhHidDeviceTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhHidDeviceTest)
