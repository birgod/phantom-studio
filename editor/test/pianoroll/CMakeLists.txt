# The Piano Roll's edits, on a clip and nothing else.
add_executable(PhNoteEditsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhNoteEditsTest.cpp)
target_link_libraries(PhNoteEditsTest PRIVATE
    PhEditor PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhNoteEditsTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}")
ph_gtest_discover_tests(PhNoteEditsTest)

# The panel on an asset, written in with the mouse and the keys, and undone.
find_package(Qt6 REQUIRED COMPONENTS Test)
add_executable(PhPianoRollPanelTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhPianoRollPanelTest.cpp)
target_link_libraries(PhPianoRollPanelTest PRIVATE
    PhEditor PhEngine Qt6::Quick Qt6::Test GTest::gtest)
set_target_properties(PhPianoRollPanelTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}")
ph_test_use_offscreen_platform(PhPianoRollPanelTest)
ph_gtest_discover_tests(PhPianoRollPanelTest)
