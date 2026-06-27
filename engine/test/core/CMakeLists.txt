add_executable(PhVariantTest ${CMAKE_CURRENT_SOURCE_DIR}/PhVariantTest.cpp)
add_executable(PhTypeTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTypeTest.cpp)
add_executable(PhObjectTest ${CMAKE_CURRENT_SOURCE_DIR}/PhObjectTest.cpp)
add_executable(PhImageTest ${CMAKE_CURRENT_SOURCE_DIR}/PhImageTest.cpp)
add_executable(PhImageOpsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhImageOpsTest.cpp)

target_link_libraries(PhVariantTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhTypeTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhObjectTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhImageTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhImageOpsTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhVariantTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhTypeTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhObjectTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhImageTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhImageOpsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhVariantTest)
ph_gtest_discover_tests(PhTypeTest)
ph_gtest_discover_tests(PhObjectTest)
ph_gtest_discover_tests(PhImageTest)
ph_gtest_discover_tests(PhImageOpsTest)
