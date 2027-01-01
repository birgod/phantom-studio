add_executable(PhOutputBindingModelTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhOutputBindingModelTest.cpp)

# Against PhEditor itself: the page's rows are the editor's own view of the
# engine's device assets and this machine's bindings.
target_link_libraries(PhOutputBindingModelTest PRIVATE
    PhEditor PhEngine Qt6::Core GTest::gtest GTest::gtest_main)

set_target_properties(PhOutputBindingModelTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhOutputBindingModelTest)

find_package(Qt6 REQUIRED COMPONENTS Test)
add_executable(PhSettingsModelTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhSettingsModelTest.cpp)

# The settings window's own commits, against the engine's settings server.
target_link_libraries(PhSettingsModelTest PRIVATE
    PhEditor PhEngine Qt6::Core Qt6::Test GTest::gtest GTest::gtest_main)

set_target_properties(PhSettingsModelTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSettingsModelTest)

# The settings window's page: pages and blocks, the search, the plugins' tabs.
add_executable(PhSettingsWindowTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhSettingsWindowTest.cpp)

target_link_libraries(PhSettingsWindowTest PRIVATE
    PhEditor PhEngine Qt6::Quick Qt6::Test GTest::gtest)

set_target_properties(PhSettingsWindowTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_test_use_offscreen_platform(PhSettingsWindowTest)
ph_gtest_discover_tests(PhSettingsWindowTest)
