add_executable(PhActuatorTest ${CMAKE_CURRENT_SOURCE_DIR}/PhActuatorTest.cpp)

target_link_libraries(PhActuatorTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhActuatorTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhActuatorTest)

add_executable(PhRobotSupervisorTest ${CMAKE_CURRENT_SOURCE_DIR}/PhRobotSupervisorTest.cpp)

target_link_libraries(PhRobotSupervisorTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhRobotSupervisorTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhRobotSupervisorTest)
