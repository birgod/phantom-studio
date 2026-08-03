add_executable(PhConsoleLanguagesTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhConsoleLanguagesTest.cpp)

# Against PhEditor itself: the panel's language list is the editor's own code,
# and the engine's fake language is where a backend that declares no `evaluate`
# comes from without depending on a language plugin.
target_link_libraries(PhConsoleLanguagesTest PRIVATE
    PhEditor PhEngine Qt6::Core GTest::gtest GTest::gtest_main)

target_include_directories(PhConsoleLanguagesTest PRIVATE
    ${CMAKE_SOURCE_DIR}/editor/src/console
    ${CMAKE_SOURCE_DIR}/engine/test/scripting)

set_target_properties(PhConsoleLanguagesTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhConsoleLanguagesTest)
