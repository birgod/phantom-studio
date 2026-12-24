# What the dialog makes of a project's export settings, drawn offscreen.
find_package(Qt6 REQUIRED COMPONENTS Test)
add_executable(PhExportModelTest ${CMAKE_CURRENT_SOURCE_DIR}/PhExportModelTest.cpp)
target_link_libraries(PhExportModelTest PRIVATE
    PhEditor PhEngine Qt6::Quick Qt6::Test GTest::gtest)
set_target_properties(PhExportModelTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}")
ph_test_use_offscreen_platform(PhExportModelTest)
ph_gtest_discover_tests(PhExportModelTest)
