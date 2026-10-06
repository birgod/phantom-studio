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

add_executable(PhCliAgentTest ${CMAKE_CURRENT_SOURCE_DIR}/PhCliAgentTest.cpp)

target_link_libraries(PhCliAgentTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhCliAgentTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhCliAgentTest)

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

add_executable(PhCodexMcpTest ${CMAKE_CURRENT_SOURCE_DIR}/PhCodexMcpTest.cpp)
target_link_libraries(PhCodexMcpTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhCodexMcpTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhCodexMcpTest)
# Its stand-in for Codex is a Python script.
ph_test_use_python(PhCodexMcpTest)

add_executable(PhAntigravityTest ${CMAKE_CURRENT_SOURCE_DIR}/PhAntigravityTest.cpp)
target_link_libraries(PhAntigravityTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhAntigravityTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhAntigravityTest)
