# The editor module a plugin would ship beside its engine module: links the
# editor, never registers into the engine.
add_library(PhTestEditorModule MODULE
    ${CMAKE_CURRENT_SOURCE_DIR}/PhTestEditorModule.cpp)
target_link_libraries(PhTestEditorModule PRIVATE PhEditor PhEngine)
set_target_properties(PhTestEditorModule PROPERTIES
    PREFIX ""
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/test-plugins/EditorModule"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/test-plugins/EditorModule"
)

add_executable(PhEditorExtensionsTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhEditorExtensionsTest.cpp)
target_link_libraries(PhEditorExtensionsTest PRIVATE
    PhEditor PhEngine Qt6::Quick Qt6::Qml GTest::gtest)
add_dependencies(PhEditorExtensionsTest PhTestEditorModule)
target_compile_definitions(PhEditorExtensionsTest PRIVATE
    PH_TEST_EDITOR_MODULE="$<TARGET_FILE:PhTestEditorModule>")
set_target_properties(PhEditorExtensionsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_test_use_offscreen_platform(PhEditorExtensionsTest)
ph_gtest_discover_tests(PhEditorExtensionsTest)
