find_package(GTest REQUIRED CONFIG)

add_executable(PhPropertyTest ${CMAKE_CURRENT_SOURCE_DIR}/core/common/PhPropertyTest.cpp)

target_link_libraries(PhPropertyTest PRIVATE PhCore GTest::gtest GTest::gtest_main)

include(GoogleTest)
gtest_discover_tests(PhPropertyTest)
