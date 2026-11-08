add_executable(PhantomPcapTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomPcapTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPcapApi.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPcapCapture.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPcapDeviceList.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPcapFrame.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPcapFrameSink.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPcapGraphSink.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPcapIndex.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPcapPacket.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPcapPlayer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPcapPlayerNode.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPcapReader.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPcapRecorder.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPcapRecorderNode.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPcapRewriter.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPcapUdpFrame.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPcapWriteNode.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPcapUdpSink.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPcapWriter.cpp
)

target_include_directories(PhantomPcapTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_compile_definitions(PhantomPcapTest PRIVATE ${PH_PCAP_DEFINITIONS})

target_link_libraries(PhantomPcapTest PRIVATE
    PhEngine
    libpcap::libpcap
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhantomPcapTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module (a
# Windows plugin exports nothing).
add_dependencies(PhantomPcapTest PhantomPcap)

# The player tests go by the clock: others running beside them make them late.
ph_gtest_discover_tests(PhantomPcapTest PROPERTIES RUN_SERIAL TRUE)
