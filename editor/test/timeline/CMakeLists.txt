add_executable(PhTimelineEditsTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhFlowingKeysTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhGradientMotionsTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhKeyCutsTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhMotionPresetsTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhOwnMotionsTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhShadowMotionsTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhShineMotionsTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhTextMotionsTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhTimelineEditsTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhWipeMotionsTest.cpp)

# The Timeline panel's edits are the editor's own code, on a timeline value
# the engine defines.
target_link_libraries(PhTimelineEditsTest PRIVATE
    PhEditor PhEngine GTest::gtest GTest::gtest_main)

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

# The engine's stand-in script language (PhFakeScriptLanguage.hpp).
target_include_directories(PhTimelineModelTest PRIVATE
    ${CMAKE_SOURCE_DIR}/engine/test/scripting)

target_link_libraries(PhTimelineModelTest PRIVATE
    PhEditor PhEngine Qt6::Gui GTest::gtest)

set_target_properties(PhTimelineModelTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_test_use_offscreen_platform(PhTimelineModelTest)
ph_gtest_discover_tests(PhTimelineModelTest)

# The panel itself, shown on such a scene and clicked.
find_package(Qt6 REQUIRED COMPONENTS Test)
add_executable(PhTimelinePanelTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhTimelinePanelTest.cpp)
target_link_libraries(PhTimelinePanelTest PRIVATE
    PhEditor PhEngine Qt6::Quick Qt6::Test Qt6::Widgets GTest::gtest)
set_target_properties(PhTimelinePanelTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}")
ph_test_use_offscreen_platform(PhTimelinePanelTest)
ph_gtest_discover_tests(PhTimelinePanelTest)
