# The prompt under the log, on a language of the engine's own tests: no plugin
# is needed. The panel is drawn offscreen.
find_package(Qt6 REQUIRED COMPONENTS Test)
add_executable(PhLogPromptTest ${CMAKE_CURRENT_SOURCE_DIR}/PhLogPromptTest.cpp)
target_link_libraries(PhLogPromptTest PRIVATE
    PhEditor PhEngine Qt6::Quick Qt6::Test GTest::gtest)
target_include_directories(PhLogPromptTest PRIVATE
    ${CMAKE_SOURCE_DIR}/engine/test/scripting)
set_target_properties(PhLogPromptTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}")
ph_test_use_offscreen_platform(PhLogPromptTest)
ph_gtest_discover_tests(PhLogPromptTest)
