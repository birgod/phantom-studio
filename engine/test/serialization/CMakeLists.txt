add_executable(PhSerializerTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSerializerTest.cpp)

target_link_libraries(PhSerializerTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSerializerTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    PDB_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

include(GoogleTest)
gtest_discover_tests(PhSerializerTest)