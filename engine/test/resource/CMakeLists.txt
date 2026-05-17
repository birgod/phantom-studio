add_executable(PhResourceTest ${CMAKE_CURRENT_SOURCE_DIR}/PhResourceTest.cpp)

target_link_libraries(PhResourceTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhResourceTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    PDB_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

include(GoogleTest)
gtest_discover_tests(PhResourceTest)
