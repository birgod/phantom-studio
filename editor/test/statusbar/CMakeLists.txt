# The bar on the engine it speaks of, drawn offscreen.
find_package(Qt6 REQUIRED COMPONENTS Test)
add_executable(PhStatusBarTest ${CMAKE_CURRENT_SOURCE_DIR}/PhStatusBarTest.cpp)
target_link_libraries(PhStatusBarTest PRIVATE
    PhEditor PhEngine Qt6::Quick Qt6::Test GTest::gtest)
set_target_properties(PhStatusBarTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}")
ph_test_use_offscreen_platform(PhStatusBarTest)
ph_gtest_discover_tests(PhStatusBarTest)
