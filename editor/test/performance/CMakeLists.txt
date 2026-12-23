# The panel on scenes that run, drawn offscreen.
find_package(Qt6 REQUIRED COMPONENTS Test)
add_executable(PhPerformanceTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhPerformanceTest.cpp)
target_link_libraries(PhPerformanceTest PRIVATE
    PhEditor PhEngine Qt6::Quick Qt6::Test GTest::gtest)
set_target_properties(PhPerformanceTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}")
ph_test_use_offscreen_platform(PhPerformanceTest)
ph_gtest_discover_tests(PhPerformanceTest)
