add_executable(PhantomClaudeTest
    PhClaudeCodeAgentTest.cpp
    PhClaudeProtocolTest.cpp
    ../src/PhClaudeCodeAgent.cpp
    ../src/PhClaudeCodeSignIn.cpp
    ../src/PhClaudeModelNodes.cpp
    ../src/PhClaudeProtocol.cpp
)

target_include_directories(PhantomClaudeTest PRIVATE ../src)
target_link_libraries(PhantomClaudeTest PRIVATE
    PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhantomClaudeTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
add_dependencies(PhantomClaudeTest PhantomClaude)
ph_gtest_discover_tests(PhantomClaudeTest)
