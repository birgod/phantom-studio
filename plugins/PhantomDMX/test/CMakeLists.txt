add_executable(PhantomDMXTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomDMXTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhDmxGdtfTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhDmxInputTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhDmxRecordingTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhDmxUsbProTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhDmxFixtures.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhDmxGdtf.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhDmxGdtfResource.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhDmxInputResource.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhDmxMerger.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhDmxOutputResource.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhDmxPackets.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhDmxReceiveNode.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhDmxRecording.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhDmxSendNode.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhDmxTransmitter.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhDmxUsbPro.cpp
)

target_include_directories(PhantomDMXTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomDMXTest PRIVATE
    PhEngine
    GTest::gtest
    GTest::gtest_main
    pugixml::pugixml
)

set_target_properties(PhantomDMXTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module (a
# Windows plugin exports nothing).
add_dependencies(PhantomDMXTest PhantomDMX)

ph_gtest_discover_tests(PhantomDMXTest)
