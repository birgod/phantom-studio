add_executable(PhSelectionModelTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhSelectionModelTest.cpp)

target_link_libraries(PhSelectionModelTest PRIVATE
    PhEditor Qt6::Core GTest::gtest GTest::gtest_main)

target_include_directories(PhSelectionModelTest PRIVATE
    ${CMAKE_SOURCE_DIR}/editor/src/common)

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

target_include_directories(PhDragItemTest PRIVATE
    ${CMAKE_SOURCE_DIR}/editor/src/common)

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

target_include_directories(PhEditorSessionTest PRIVATE
    ${CMAKE_SOURCE_DIR}/editor/src/common)

set_target_properties(PhEditorSessionTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhEditorSessionTest)
