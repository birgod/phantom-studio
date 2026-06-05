add_executable(PhCommandTest ${CMAKE_CURRENT_SOURCE_DIR}/PhCommandTest.cpp)

target_link_libraries(PhCommandTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhCommandTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    PDB_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

include(GoogleTest)
gtest_discover_tests(PhCommandTest)
