add_executable(PhSocketTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSocketTest.cpp)

target_link_libraries(PhSocketTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSocketTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSocketTest)

add_executable(PhHttpTest ${CMAKE_CURRENT_SOURCE_DIR}/PhHttpTest.cpp)

target_link_libraries(PhHttpTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhHttpTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhHttpTest)
