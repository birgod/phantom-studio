add_executable(PhMatrixTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMatrixTest.cpp)
add_executable(PhVectorTest ${CMAKE_CURRENT_SOURCE_DIR}/PhVectorTest.cpp)
add_executable(PhQuaternionTest ${CMAKE_CURRENT_SOURCE_DIR}/PhQuaternionTest.cpp)
add_executable(PhTransformTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTransformTest.cpp)
add_executable(PhRandomTest ${CMAKE_CURRENT_SOURCE_DIR}/PhRandomTest.cpp)

target_link_libraries(PhMatrixTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhVectorTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhQuaternionTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhTransformTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhRandomTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhMatrixTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    PDB_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

set_target_properties(PhVectorTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    PDB_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

set_target_properties(PhQuaternionTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    PDB_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

set_target_properties(PhTransformTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    PDB_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

set_target_properties(PhRandomTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    PDB_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

include(GoogleTest)
gtest_discover_tests(PhMatrixTest)
gtest_discover_tests(PhVectorTest)
gtest_discover_tests(PhQuaternionTest)
gtest_discover_tests(PhTransformTest)
gtest_discover_tests(PhRandomTest)
