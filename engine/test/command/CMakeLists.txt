add_executable(PhCommandTest ${CMAKE_CURRENT_SOURCE_DIR}/PhCommandTest.cpp)

target_link_libraries(PhCommandTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhCommandTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhCommandTest)

add_executable(PhEditPathCommandTest ${CMAKE_CURRENT_SOURCE_DIR}/PhEditPathCommandTest.cpp)

target_link_libraries(PhEditPathCommandTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhEditPathCommandTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhEditPathCommandTest)
