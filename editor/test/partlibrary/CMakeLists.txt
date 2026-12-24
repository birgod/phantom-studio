# The panel on a library made up here, drawn offscreen.
find_package(Qt6 REQUIRED COMPONENTS Test)
add_executable(PhPartsPanelTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhPartsPanelTest.cpp)
target_link_libraries(PhPartsPanelTest PRIVATE
    PhEditor PhEngine Qt6::Quick Qt6::Test Qt6::Widgets GTest::gtest)
set_target_properties(PhPartsPanelTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}")
ph_test_use_offscreen_platform(PhPartsPanelTest)
ph_gtest_discover_tests(PhPartsPanelTest)
