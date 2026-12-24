add_executable(PhantomMQTTTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomMQTTTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhMqttConnectionResource.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhMqttHomeDevice.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhMqttHomeDeviceNode.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhMqttNodes.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhMqttPacket.cpp
)

# The engine's certificates for TLS on the loopback.
target_include_directories(PhantomMQTTTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
    ${CMAKE_SOURCE_DIR}/engine/test/network
)

target_link_libraries(PhantomMQTTTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhantomMQTTTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module (a
# Windows plugin exports nothing).
add_dependencies(PhantomMQTTTest PhantomMQTT)

ph_gtest_discover_tests(PhantomMQTTTest)
