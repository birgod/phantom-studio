add_executable(PhOutlinerModelTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhOutlinerModelTest.cpp)

target_link_libraries(PhOutlinerModelTest PRIVATE
    PhEditor PhEngine Qt6::Core GTest::gtest)

target_include_directories(PhOutlinerModelTest PRIVATE
    ${CMAKE_SOURCE_DIR}/editor/src/outliner)

set_target_properties(PhOutlinerModelTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhOutlinerModelTest)
