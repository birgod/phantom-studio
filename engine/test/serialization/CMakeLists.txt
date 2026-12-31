add_executable(PhSerializerTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSerializerTest.cpp)

target_link_libraries(PhSerializerTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSerializerTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSerializerTest)

add_executable(PhArchiveTest ${CMAKE_CURRENT_SOURCE_DIR}/PhArchiveTest.cpp)

target_link_libraries(PhArchiveTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhArchiveTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhArchiveTest)

add_executable(PhFrameCacheTest ${CMAKE_CURRENT_SOURCE_DIR}/PhFrameCacheTest.cpp)

target_link_libraries(PhFrameCacheTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhFrameCacheTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhFrameCacheTest)
