add_executable(PhScriptingServerTest ${CMAKE_CURRENT_SOURCE_DIR}/PhScriptingServerTest.cpp)
add_executable(PhConsoleServerTest ${CMAKE_CURRENT_SOURCE_DIR}/PhConsoleServerTest.cpp)
add_executable(PhScriptClassTest ${CMAKE_CURRENT_SOURCE_DIR}/PhScriptClassTest.cpp)
add_executable(PhScriptDescriptionTest ${CMAKE_CURRENT_SOURCE_DIR}/PhScriptDescriptionTest.cpp)
add_executable(PhScriptStubTest ${CMAKE_CURRENT_SOURCE_DIR}/PhScriptStubTest.cpp)
add_executable(PhScriptOutputTest ${CMAKE_CURRENT_SOURCE_DIR}/PhScriptOutputTest.cpp)
add_executable(PhScriptNamingTest ${CMAKE_CURRENT_SOURCE_DIR}/PhScriptNamingTest.cpp)
add_executable(PhScriptHookTest ${CMAKE_CURRENT_SOURCE_DIR}/PhScriptHookTest.cpp)
add_executable(PhScriptPortTest ${CMAKE_CURRENT_SOURCE_DIR}/PhScriptPortTest.cpp)
add_executable(PhScriptHandleTest ${CMAKE_CURRENT_SOURCE_DIR}/PhScriptHandleTest.cpp)
add_executable(PhScriptPackageServerTest ${CMAKE_CURRENT_SOURCE_DIR}/PhScriptPackageServerTest.cpp)
add_executable(PhScriptLibraryProjectTest ${CMAKE_CURRENT_SOURCE_DIR}/PhScriptLibraryProjectTest.cpp)

target_link_libraries(PhScriptingServerTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhConsoleServerTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhScriptClassTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhScriptDescriptionTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhScriptStubTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhScriptOutputTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhScriptNamingTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhScriptHookTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhScriptPortTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhScriptHandleTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhScriptPackageServerTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhScriptLibraryProjectTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhScriptingServerTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhConsoleServerTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhScriptClassTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhScriptDescriptionTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhScriptingServerTest)
ph_gtest_discover_tests(PhConsoleServerTest)
ph_gtest_discover_tests(PhScriptPackageServerTest)
set_target_properties(PhScriptStubTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhScriptClassTest)
ph_gtest_discover_tests(PhScriptDescriptionTest)
ph_gtest_discover_tests(PhScriptStubTest)
# The stubs are compiled with Python to see that they are Python.
ph_test_use_python(PhScriptStubTest)

set_target_properties(PhScriptOutputTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhScriptOutputTest)

set_target_properties(PhScriptNamingTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhScriptNamingTest)

set_target_properties(PhScriptHookTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhScriptPortTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhScriptHookTest)
ph_gtest_discover_tests(PhScriptPortTest)

set_target_properties(PhScriptHandleTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhScriptHandleTest)

set_target_properties(PhScriptPackageServerTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhScriptLibraryProjectTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhScriptLibraryProjectTest)
