add_executable(PhKinematicsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhKinematicsTest.cpp)

target_link_libraries(PhKinematicsTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhKinematicsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhKinematicsTest)
