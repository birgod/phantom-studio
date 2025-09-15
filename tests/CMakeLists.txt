find_package(GTest REQUIRED CONFIG)

add_executable(PhPropertyTest ${CMAKE_CURRENT_SOURCE_DIR}/core/common/PhPropertyTest.cpp)
add_executable(PhObjectTest ${CMAKE_CURRENT_SOURCE_DIR}/core/common/PhObjectTest.cpp)

target_link_libraries(PhPropertyTest PRIVATE PhCore GTest::gtest GTest::gtest_main)
target_link_libraries(PhObjectTest PRIVATE PhCore GTest::gtest GTest::gtest_main)

include(GoogleTest)
gtest_discover_tests(PhPropertyTest)
gtest_discover_tests(PhObjectTest)
