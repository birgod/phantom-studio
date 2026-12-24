# The panel on a site made up here, drawn offscreen.
find_package(Qt6 REQUIRED COMPONENTS Test)
add_executable(PhOnlineAssetsPanelTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhOnlineAssetsPanelTest.cpp)
target_link_libraries(PhOnlineAssetsPanelTest PRIVATE
    PhEditor PhEngine Qt6::Quick Qt6::Test Qt6::Widgets GTest::gtest)
set_target_properties(PhOnlineAssetsPanelTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}")
ph_test_use_offscreen_platform(PhOnlineAssetsPanelTest)
ph_gtest_discover_tests(PhOnlineAssetsPanelTest)
