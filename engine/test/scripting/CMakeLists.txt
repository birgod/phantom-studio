add_executable(PhScriptingServerTest ${CMAKE_CURRENT_SOURCE_DIR}/PhScriptingServerTest.cpp)
add_executable(PhConsoleServerTest ${CMAKE_CURRENT_SOURCE_DIR}/PhConsoleServerTest.cpp)
add_executable(PhScriptClassTest ${CMAKE_CURRENT_SOURCE_DIR}/PhScriptClassTest.cpp)
add_executable(PhScriptStubTest ${CMAKE_CURRENT_SOURCE_DIR}/PhScriptStubTest.cpp)
add_executable(PhScriptOutputTest ${CMAKE_CURRENT_SOURCE_DIR}/PhScriptOutputTest.cpp)

target_link_libraries(PhScriptingServerTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhConsoleServerTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhScriptClassTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhScriptStubTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhScriptOutputTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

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

ph_gtest_discover_tests(PhScriptingServerTest)
ph_gtest_discover_tests(PhConsoleServerTest)
set_target_properties(PhScriptStubTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhScriptClassTest)
ph_gtest_discover_tests(PhScriptStubTest)

set_target_properties(PhScriptOutputTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhScriptOutputTest)
