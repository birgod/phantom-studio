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
