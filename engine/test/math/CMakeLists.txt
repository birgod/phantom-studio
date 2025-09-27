add_executable(PhMatrixTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMatrixTest.cpp)
add_executable(PhVectorTest ${CMAKE_CURRENT_SOURCE_DIR}/PhVectorTest.cpp)

target_link_libraries(PhMatrixTest PRIVATE PhMath GTest::gtest GTest::gtest_main)
target_link_libraries(PhVectorTest PRIVATE PhMath GTest::gtest GTest::gtest_main)

include(GoogleTest)
gtest_discover_tests(PhMatrixTest)
gtest_discover_tests(PhVectorTest)
