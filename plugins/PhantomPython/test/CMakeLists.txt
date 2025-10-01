add_executable(PhantomPythonTest ${CMAKE_CURRENT_SOURCE_DIR}/PhantomPythonTest.cpp)

target_link_libraries(PhantomPythonTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhantomPythonTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    PDB_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

include(GoogleTest)
gtest_discover_tests(PhantomPythonTest)
