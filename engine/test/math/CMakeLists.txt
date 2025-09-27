add_executable(PhMatrixTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMatrixTest.cpp)

target_link_libraries(PhMatrixTest PRIVATE PhMath GTest::gtest GTest::gtest_main)

include(GoogleTest)
gtest_discover_tests(PhMatrixTest)
