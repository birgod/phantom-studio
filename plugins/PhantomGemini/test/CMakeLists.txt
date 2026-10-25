add_executable(PhantomGeminiTest
    PhGeminiProtocolTest.cpp
    PhAntigravityAgentTest.cpp
    ../src/PhAntigravityAgent.cpp
    ../src/PhGeminiApi.cpp
    ../src/PhGeminiProtocol.cpp
    ../src/PhGeminiProvider.cpp
    ../src/PhGeminiSettings.cpp
    ../src/PhGeminiSpeechNodes.cpp
)

target_include_directories(PhantomGeminiTest PRIVATE ../src)
target_link_libraries(PhantomGeminiTest PRIVATE
    PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhantomGeminiTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
add_dependencies(PhantomGeminiTest PhantomGemini)
ph_gtest_discover_tests(PhantomGeminiTest)
