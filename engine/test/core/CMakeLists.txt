add_executable(PhVariantTest ${CMAKE_CURRENT_SOURCE_DIR}/PhVariantTest.cpp)
add_executable(PhTypeTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTypeTest.cpp)

target_link_libraries(PhVariantTest PRIVATE PhCore GTest::gtest GTest::gtest_main)
target_link_libraries(PhTypeTest PRIVATE PhCore GTest::gtest GTest::gtest_main)

include(GoogleTest)
gtest_discover_tests(PhVariantTest)
gtest_discover_tests(PhTypeTest)
