# The styles of texts: what they are, how they are put on a text and the dialog
# they are chosen in.
add_executable(PhTextStylesTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTextStylesTest.cpp)
target_link_libraries(PhTextStylesTest PRIVATE
    PhEditor PhEngine Qt6::Widgets GTest::gtest)
set_target_properties(PhTextStylesTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_test_use_offscreen_platform(PhTextStylesTest)
ph_gtest_discover_tests(PhTextStylesTest)