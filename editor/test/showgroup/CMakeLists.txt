# The panel on machines made up here, drawn offscreen.
find_package(Qt6 REQUIRED COMPONENTS Test)
add_executable(PhShowGroupPanelTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhShowGroupPanelTest.cpp)
target_link_libraries(PhShowGroupPanelTest PRIVATE
    PhEditor PhEngine Qt6::Quick Qt6::Test GTest::gtest)
set_target_properties(PhShowGroupPanelTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}")
ph_test_use_offscreen_platform(PhShowGroupPanelTest)
ph_gtest_discover_tests(PhShowGroupPanelTest)
