add_executable(PhSocketTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSocketTest.cpp)

target_link_libraries(PhSocketTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSocketTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSocketTest)

add_executable(PhHttpTest ${CMAKE_CURRENT_SOURCE_DIR}/PhHttpTest.cpp)

target_link_libraries(PhHttpTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhHttpTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhHttpTest)

add_executable(PhWebSocketTest ${CMAKE_CURRENT_SOURCE_DIR}/PhWebSocketTest.cpp)

target_link_libraries(PhWebSocketTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhWebSocketTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhWebSocketTest)

add_executable(PhJsonRpcTest ${CMAKE_CURRENT_SOURCE_DIR}/PhJsonRpcTest.cpp)

target_link_libraries(PhJsonRpcTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhJsonRpcTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhJsonRpcTest)

add_executable(PhReflectionRpcTest ${CMAKE_CURRENT_SOURCE_DIR}/PhReflectionRpcTest.cpp)

target_link_libraries(PhReflectionRpcTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhReflectionRpcTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhReflectionRpcTest)

add_executable(PhNetworkServerTest ${CMAKE_CURRENT_SOURCE_DIR}/PhNetworkServerTest.cpp)

target_link_libraries(PhNetworkServerTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhNetworkServerTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhNetworkServerTest)

add_executable(PhUdpNodeTest ${CMAKE_CURRENT_SOURCE_DIR}/PhUdpNodeTest.cpp)

target_link_libraries(PhUdpNodeTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhUdpNodeTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhUdpNodeTest)

add_executable(PhWakeOnLanTest ${CMAKE_CURRENT_SOURCE_DIR}/PhWakeOnLanTest.cpp)

target_link_libraries(PhWakeOnLanTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhWakeOnLanTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhWakeOnLanTest)

add_executable(PhTcpNodeTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTcpNodeTest.cpp)

target_link_libraries(PhTcpNodeTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhTcpNodeTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhTcpNodeTest)

add_executable(PhHttpNodeTest ${CMAKE_CURRENT_SOURCE_DIR}/PhHttpNodeTest.cpp)

target_link_libraries(PhHttpNodeTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhHttpNodeTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhHttpNodeTest)

add_executable(PhHttpServerNodeTest ${CMAKE_CURRENT_SOURCE_DIR}/PhHttpServerNodeTest.cpp)

target_link_libraries(PhHttpServerNodeTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhHttpServerNodeTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhHttpServerNodeTest)

add_executable(PhWebSocketNodeTest ${CMAKE_CURRENT_SOURCE_DIR}/PhWebSocketNodeTest.cpp)

target_link_libraries(PhWebSocketNodeTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhWebSocketNodeTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhWebSocketNodeTest)

add_executable(PhTlsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTlsTest.cpp)

target_link_libraries(PhTlsTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhTlsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhTlsTest)

add_executable(PhOscTest ${CMAKE_CURRENT_SOURCE_DIR}/PhOscTest.cpp)

target_link_libraries(PhOscTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhOscTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhOscTest)

add_executable(PhBinaryFormatTest ${CMAKE_CURRENT_SOURCE_DIR}/PhBinaryFormatTest.cpp)

target_link_libraries(PhBinaryFormatTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhBinaryFormatTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhBinaryFormatTest)

add_executable(PhHttpRouterTest ${CMAKE_CURRENT_SOURCE_DIR}/PhHttpRouterTest.cpp)

target_link_libraries(PhHttpRouterTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhHttpRouterTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhHttpRouterTest)

add_executable(PhWebhookSignatureTest ${CMAKE_CURRENT_SOURCE_DIR}/PhWebhookSignatureTest.cpp)

target_link_libraries(PhWebhookSignatureTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhWebhookSignatureTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhWebhookSignatureTest)

add_executable(PhWebhookReceiverTest ${CMAKE_CURRENT_SOURCE_DIR}/PhWebhookReceiverTest.cpp)

target_link_libraries(PhWebhookReceiverTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhWebhookReceiverTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhWebhookReceiverTest)

add_executable(PhWebhookSenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhWebhookSenderTest.cpp)

target_link_libraries(PhWebhookSenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhWebhookSenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhWebhookSenderTest)

add_executable(PhTlsStreamTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTlsStreamTest.cpp)

target_link_libraries(PhTlsStreamTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhTlsStreamTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhTlsStreamTest)

add_executable(PhMimeMessageTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMimeMessageTest.cpp)

target_link_libraries(PhMimeMessageTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhMimeMessageTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhMimeMessageTest)

add_executable(PhMailSenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMailSenderTest.cpp)

target_link_libraries(PhMailSenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhMailSenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhMailSenderTest)

add_executable(PhMailboxTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMailboxTest.cpp)

target_link_libraries(PhMailboxTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhMailboxTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhMailboxTest)

add_executable(PhRetryTest ${CMAKE_CURRENT_SOURCE_DIR}/PhRetryTest.cpp)

target_link_libraries(PhRetryTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhRetryTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhRetryTest)

add_executable(PhOAuth2Test ${CMAKE_CURRENT_SOURCE_DIR}/PhOAuth2Test.cpp)

target_link_libraries(PhOAuth2Test PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhOAuth2Test PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhOAuth2Test)

add_executable(PhWorkflowTriggerTest ${CMAKE_CURRENT_SOURCE_DIR}/PhWorkflowTriggerTest.cpp)

target_link_libraries(PhWorkflowTriggerTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhWorkflowTriggerTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhWorkflowTriggerTest)

add_executable(PhChatFormTest ${CMAKE_CURRENT_SOURCE_DIR}/PhChatFormTest.cpp)

target_link_libraries(PhChatFormTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhChatFormTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhChatFormTest)

add_executable(PhMdnsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMdnsTest.cpp)

target_link_libraries(PhMdnsTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhMdnsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhMdnsTest)

add_executable(PhTuioTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTuioTest.cpp)

target_link_libraries(PhTuioTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhTuioTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhTuioTest)

add_executable(PhTuioDeviceTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTuioDeviceTest.cpp)

target_link_libraries(PhTuioDeviceTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhTuioDeviceTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhTuioDeviceTest)

add_executable(PhShowGroupTest ${CMAKE_CURRENT_SOURCE_DIR}/PhShowGroupTest.cpp)

target_link_libraries(PhShowGroupTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhShowGroupTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhShowGroupTest)

add_executable(PhShowGroupServerTest ${CMAKE_CURRENT_SOURCE_DIR}/PhShowGroupServerTest.cpp)

target_link_libraries(PhShowGroupServerTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhShowGroupServerTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhShowGroupServerTest)
