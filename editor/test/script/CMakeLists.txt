add_executable(PhTextEditorModelTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhTextEditorModelTest.cpp)

# Against PhEditor itself: the document is the editor's own model, and the
# object it reads belongs to the engine. The fake language comes along so a
# scripted object exists without a language plugin.
target_link_libraries(PhTextEditorModelTest PRIVATE
    PhEditor PhEngine Qt6::Core GTest::gtest GTest::gtest_main)

target_include_directories(PhTextEditorModelTest PRIVATE
    ${CMAKE_SOURCE_DIR}/editor/src/script
    ${CMAKE_SOURCE_DIR}/engine/test/scripting)

set_target_properties(PhTextEditorModelTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhTextEditorModelTest)
