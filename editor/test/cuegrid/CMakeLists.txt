# The Cue Grid panel's edits, on a layout and nothing else.
add_executable(PhCueGridEditsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhCueGridEditsTest.cpp)
target_link_libraries(PhCueGridEditsTest PRIVATE
    PhEditor PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhCueGridEditsTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}")
ph_gtest_discover_tests(PhCueGridEditsTest)

# The panel on an asset, played and edited with the mouse and the keys, and undone.
find_package(Qt6 REQUIRED COMPONENTS Test)
add_executable(PhCueGridPanelTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhCueGridPanelTest.cpp)
target_link_libraries(PhCueGridPanelTest PRIVATE
    PhEditor PhEngine Qt6::Quick Qt6::Test GTest::gtest)
set_target_properties(PhCueGridPanelTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}")
ph_test_use_offscreen_platform(PhCueGridPanelTest)
ph_gtest_discover_tests(PhCueGridPanelTest)
