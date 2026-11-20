add_executable(PhVideoFramePoolTest ${CMAKE_CURRENT_SOURCE_DIR}/PhVideoFramePoolTest.cpp)

target_link_libraries(PhVideoFramePoolTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhVideoFramePoolTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhVideoFramePoolTest)

add_executable(PhMediaDecoderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMediaDecoderTest.cpp)

target_link_libraries(PhMediaDecoderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhMediaDecoderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhMediaDecoderTest)

add_executable(PhMediaStreamTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMediaStreamTest.cpp)

target_link_libraries(PhMediaStreamTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhMediaStreamTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhMediaStreamTest)
