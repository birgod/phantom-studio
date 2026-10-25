add_executable(PhantomOpenAITest
    PhOpenAIProtocolTest.cpp
    PhCodexAgentTest.cpp
    ../src/PhCodexAgent.cpp
    ../src/PhOpenAIApi.cpp
    ../src/PhOpenAIModelNodes.cpp
    ../src/PhOpenAIProtocol.cpp
    ../src/PhOpenAIProvider.cpp
    ../src/PhOpenAISettings.cpp
    ../src/PhOpenAISpeechNodes.cpp
)

target_include_directories(PhantomOpenAITest PRIVATE ../src)
target_link_libraries(PhantomOpenAITest PRIVATE
    PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhantomOpenAITest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
add_dependencies(PhantomOpenAITest PhantomOpenAI)
ph_gtest_discover_tests(PhantomOpenAITest)
# Its stand-in for Codex is a Python script.
ph_test_use_python(PhantomOpenAITest)
