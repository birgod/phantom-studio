add_executable(PhTimelineEditsTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhTimelineEditsTest.cpp)

# The Timeline panel's edits are the editor's own code, on a timeline value
# the engine defines.
target_link_libraries(PhTimelineEditsTest PRIVATE
    PhEditor PhEngine GTest::gtest GTest::gtest_main)

target_include_directories(PhTimelineEditsTest PRIVATE
    ${CMAKE_SOURCE_DIR}/editor/src/timeline)

set_target_properties(PhTimelineEditsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhTimelineEditsTest)

# The panel's model against a registered scene: its snapshots, its edits as
# undoable commands, and how an undo made elsewhere reaches it.
add_executable(PhTimelineModelTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhTimelineModelTest.cpp)

target_link_libraries(PhTimelineModelTest PRIVATE
    PhEditor PhEngine Qt6::Core GTest::gtest)

target_include_directories(PhTimelineModelTest PRIVATE
    ${CMAKE_SOURCE_DIR}/editor/src/timeline
    ${CMAKE_SOURCE_DIR}/editor/src/common)

set_target_properties(PhTimelineModelTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhTimelineModelTest)
