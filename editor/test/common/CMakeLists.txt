add_executable(PhSelectionModelTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhSelectionModelTest.cpp)

target_link_libraries(PhSelectionModelTest PRIVATE
    PhEditor Qt6::Core GTest::gtest GTest::gtest_main)

set_target_properties(PhSelectionModelTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSelectionModelTest)

add_executable(PhDragItemTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhDragItemTest.cpp)

target_link_libraries(PhDragItemTest PRIVATE
    PhEditor Qt6::Core GTest::gtest GTest::gtest_main)

set_target_properties(PhDragItemTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhDragItemTest)

add_executable(PhEditorSessionTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhEditorSessionTest.cpp)

target_link_libraries(PhEditorSessionTest PRIVATE
    PhEditor Qt6::Core GTest::gtest GTest::gtest_main)

set_target_properties(PhEditorSessionTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhEditorSessionTest)

add_executable(PhIconProviderTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhIconProviderTest.cpp)

target_link_libraries(PhIconProviderTest PRIVATE
    PhEditor Qt6::Quick GTest::gtest GTest::gtest_main)

set_target_properties(PhIconProviderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhIconProviderTest)

add_executable(PhFontSearchTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhFontSearchTest.cpp)

target_link_libraries(PhFontSearchTest PRIVATE
    PhEditor PhEngine Qt6::Quick GTest::gtest)

set_target_properties(PhFontSearchTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_test_use_offscreen_platform(PhFontSearchTest)
ph_gtest_discover_tests(PhFontSearchTest)

add_executable(PhInstalledFontChoicesTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhInstalledFontChoicesTest.cpp)

target_link_libraries(PhInstalledFontChoicesTest PRIVATE
    PhEditor PhEngine Qt6::Quick GTest::gtest)

set_target_properties(PhInstalledFontChoicesTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_test_use_offscreen_platform(PhInstalledFontChoicesTest)
ph_gtest_discover_tests(PhInstalledFontChoicesTest)

add_executable(PhUserDialogTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhUserDialogTest.cpp)

target_link_libraries(PhUserDialogTest PRIVATE
    PhEditor Qt6::QuickWidgets GTest::gtest)

set_target_properties(PhUserDialogTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_test_use_offscreen_platform(PhUserDialogTest)
ph_gtest_discover_tests(PhUserDialogTest)
