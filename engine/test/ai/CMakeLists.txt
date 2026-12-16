add_executable(PhMcpServerTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMcpServerTest.cpp)

target_link_libraries(PhMcpServerTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhMcpServerTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhMcpServerTest)

add_executable(PhMcpHttpTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMcpHttpTest.cpp)

target_link_libraries(PhMcpHttpTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhMcpHttpTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhMcpHttpTest)

add_executable(PhLlmNodeTest ${CMAKE_CURRENT_SOURCE_DIR}/PhLlmNodeTest.cpp)

target_link_libraries(PhLlmNodeTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhLlmNodeTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhLlmNodeTest)

add_executable(PhApiAgentTest ${CMAKE_CURRENT_SOURCE_DIR}/PhApiAgentTest.cpp)

target_link_libraries(PhApiAgentTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhApiAgentTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhApiAgentTest)

add_executable(PhAgentSessionTest ${CMAKE_CURRENT_SOURCE_DIR}/PhAgentSessionTest.cpp)

target_link_libraries(PhAgentSessionTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhAgentSessionTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhAgentSessionTest)

add_executable(PhAgentNodeTest ${CMAKE_CURRENT_SOURCE_DIR}/PhAgentNodeTest.cpp)

target_link_libraries(PhAgentNodeTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhAgentNodeTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhAgentNodeTest)

add_executable(PhAgentGraphToolTest ${CMAKE_CURRENT_SOURCE_DIR}/PhAgentGraphToolTest.cpp)

target_link_libraries(PhAgentGraphToolTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhAgentGraphToolTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhAgentGraphToolTest)

add_executable(PhMemoryVectorIndexTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMemoryVectorIndexTest.cpp)
target_link_libraries(PhMemoryVectorIndexTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhMemoryVectorIndexTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhMemoryVectorIndexTest)

add_executable(PhKnowledgeBaseTest ${CMAKE_CURRENT_SOURCE_DIR}/PhKnowledgeBaseTest.cpp)
target_link_libraries(PhKnowledgeBaseTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhKnowledgeBaseTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhKnowledgeBaseTest)

add_executable(PhRagNodesTest ${CMAKE_CURRENT_SOURCE_DIR}/PhRagNodesTest.cpp)
target_link_libraries(PhRagNodesTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhRagNodesTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhRagNodesTest)

add_executable(PhKnowledgeBaseResourceTest ${CMAKE_CURRENT_SOURCE_DIR}/PhKnowledgeBaseResourceTest.cpp)
target_link_libraries(PhKnowledgeBaseResourceTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhKnowledgeBaseResourceTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhKnowledgeBaseResourceTest)

add_executable(PhVisionNodeTest ${CMAKE_CURRENT_SOURCE_DIR}/PhVisionNodeTest.cpp)
target_link_libraries(PhVisionNodeTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhVisionNodeTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhVisionNodeTest)

add_executable(PhSettingsToolsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSettingsToolsTest.cpp)

target_link_libraries(PhSettingsToolsTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSettingsToolsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSettingsToolsTest)

add_executable(PhCommandToolTest ${CMAKE_CURRENT_SOURCE_DIR}/PhCommandToolTest.cpp)

target_link_libraries(PhCommandToolTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhCommandToolTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhCommandToolTest)

add_executable(PhSubsystemToolTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSubsystemToolTest.cpp)

target_link_libraries(PhSubsystemToolTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSubsystemToolTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSubsystemToolTest)

add_executable(PhAiModelResourceTest ${CMAKE_CURRENT_SOURCE_DIR}/PhAiModelResourceTest.cpp)
target_link_libraries(PhAiModelResourceTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhAiModelResourceTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhAiModelResourceTest)

add_executable(PhTextToSpeechTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTextToSpeechTest.cpp)
target_link_libraries(PhTextToSpeechTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhTextToSpeechTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhTextToSpeechTest)

add_executable(PhMcpClientTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMcpClientTest.cpp)

target_link_libraries(PhMcpClientTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
ph_test_use_python(PhMcpClientTest)

set_target_properties(PhMcpClientTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhMcpClientTest)

add_executable(PhStructuredOutputTest ${CMAKE_CURRENT_SOURCE_DIR}/PhStructuredOutputTest.cpp)

target_link_libraries(PhStructuredOutputTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhStructuredOutputTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhStructuredOutputTest)

add_executable(PhTextChunkerTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTextChunkerTest.cpp)
target_link_libraries(PhTextChunkerTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhTextChunkerTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhTextChunkerTest)
