add_executable(PhPropertyEditsTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhPropertyEditsTest.cpp)

# Against PhEditor itself: the panel's edits are what is under test, and they
# are the editor's own code. The engine's script test helpers come along for the
# ride -- a component with a list or a dictionary on it is what an edit needs,
# and the fake language is where one comes from.
target_link_libraries(PhPropertyEditsTest PRIVATE
    PhEditor PhEngine Qt6::Core GTest::gtest)

target_include_directories(PhPropertyEditsTest PRIVATE
    ${CMAKE_SOURCE_DIR}/editor/src/property
    ${CMAKE_SOURCE_DIR}/engine/test/scripting)

set_target_properties(PhPropertyEditsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhPropertyEditsTest)

find_package(Qt6 REQUIRED COMPONENTS Test)
add_executable(PhPropertyControlsTest PhPropertyControlsTest.cpp)
target_link_libraries(PhPropertyControlsTest PRIVATE
    PhEditor Qt6::Quick Qt6::Test GTest::gtest)
set_target_properties(PhPropertyControlsTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}")
ph_test_use_offscreen_platform(PhPropertyControlsTest)
# QtTest is not one of the editor's own libraries, so a deployment of them
# beside it leaves this one out.
if(WIN32)
    add_custom_command(TARGET PhPropertyControlsTest POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:Qt6::Test>" "${PH_BIN_DIR}")
endif()
ph_gtest_discover_tests(PhPropertyControlsTest)
