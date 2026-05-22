add_executable(PhFileTest ${CMAKE_CURRENT_SOURCE_DIR}/PhFileTest.cpp)

target_link_libraries(PhFileTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhFileTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    PDB_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

include(GoogleTest)
gtest_discover_tests(PhFileTest)

add_executable(PhThreadTest ${CMAKE_CURRENT_SOURCE_DIR}/PhThreadTest.cpp)

target_link_libraries(PhThreadTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhThreadTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    PDB_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

gtest_discover_tests(PhThreadTest)
