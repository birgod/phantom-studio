add_executable(PhSequencerEditsTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhSequencerEditsTest.cpp)

# The sequencer's arrangement edits are the editor's own code, on a timeline
# value the engine defines.
target_link_libraries(PhSequencerEditsTest PRIVATE
    PhEditor PhEngine GTest::gtest GTest::gtest_main)

target_include_directories(PhSequencerEditsTest PRIVATE
    ${CMAKE_SOURCE_DIR}/editor/src/timeline)

set_target_properties(PhSequencerEditsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSequencerEditsTest)

# The panel's model against a registered scene: its snapshots, its edits as
# undoable commands, and how an undo made elsewhere reaches it.
add_executable(PhSequencerModelTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhSequencerModelTest.cpp)

target_link_libraries(PhSequencerModelTest PRIVATE
    PhEditor PhEngine Qt6::Core GTest::gtest)

target_include_directories(PhSequencerModelTest PRIVATE
    ${CMAKE_SOURCE_DIR}/editor/src/timeline
    ${CMAKE_SOURCE_DIR}/editor/src/common)

set_target_properties(PhSequencerModelTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSequencerModelTest)
