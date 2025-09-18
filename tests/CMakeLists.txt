find_package(GTest REQUIRED CONFIG)

add_executable(PhVariantTest ${CMAKE_CURRENT_SOURCE_DIR}/core/common/PhVariantTest.cpp)
add_executable(PhClassTest ${CMAKE_CURRENT_SOURCE_DIR}/core/common/PhClassTest.cpp)
add_executable(PhObjectTest ${CMAKE_CURRENT_SOURCE_DIR}/core/common/PhObjectTest.cpp)

target_link_libraries(PhVariantTest PRIVATE PhCore GTest::gtest GTest::gtest_main)
target_link_libraries(PhClassTest PRIVATE PhCore GTest::gtest GTest::gtest_main)
target_link_libraries(PhObjectTest PRIVATE PhCore GTest::gtest GTest::gtest_main)

include(GoogleTest)
gtest_discover_tests(PhVariantTest)
gtest_discover_tests(PhClassTest)
gtest_discover_tests(PhObjectTest)
