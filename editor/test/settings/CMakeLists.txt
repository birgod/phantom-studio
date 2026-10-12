add_executable(PhOutputBindingModelTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhOutputBindingModelTest.cpp)

# Against PhEditor itself: the page's rows are the editor's own view of the
# engine's device assets and this machine's bindings.
target_link_libraries(PhOutputBindingModelTest PRIVATE
    PhEditor PhEngine Qt6::Core GTest::gtest GTest::gtest_main)

target_include_directories(PhOutputBindingModelTest PRIVATE
    ${CMAKE_SOURCE_DIR}/editor/src/settings
    ${CMAKE_SOURCE_DIR}/editor/src/common)

set_target_properties(PhOutputBindingModelTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhOutputBindingModelTest)

add_executable(PhSettingsModelTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhSettingsModelTest.cpp)

# The settings window's own commits, against the engine's settings server.
target_link_libraries(PhSettingsModelTest PRIVATE
    PhEditor PhEngine Qt6::Core GTest::gtest GTest::gtest_main)

target_include_directories(PhSettingsModelTest PRIVATE
    ${CMAKE_SOURCE_DIR}/editor/src/settings
    ${CMAKE_SOURCE_DIR}/editor/src/property)

set_target_properties(PhSettingsModelTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSettingsModelTest)
