add_executable(PhOutlinerModelTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhOutlinerModelTest.cpp)

target_link_libraries(PhOutlinerModelTest PRIVATE
    PhEditor PhEngine Qt6::Core GTest::gtest)

set_target_properties(PhOutlinerModelTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhOutlinerModelTest)

# The panel over that model: what a row shows, and what a click on it does.
find_package(Qt6 REQUIRED COMPONENTS Test)
add_executable(PhOutlinerPanelTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhOutlinerPanelTest.cpp)

target_link_libraries(PhOutlinerPanelTest PRIVATE
    PhEditor PhEngine Qt6::Quick Qt6::Test GTest::gtest)

set_target_properties(PhOutlinerPanelTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_test_use_offscreen_platform(PhOutlinerPanelTest)
ph_gtest_discover_tests(PhOutlinerPanelTest)
