add_executable(PhantomWebRTCTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomWebRTCTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhWebRtcBroadcast.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhWebRtcIngest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhWebRtcOpus.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhWebRtcPeer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhWebRtcServer.cpp
)

target_include_directories(PhantomWebRTCTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomWebRTCTest PRIVATE PhEngine GTest::gtest GTest::gtest_main
    ${PH_WEBRTC_LIBS})

set_target_properties(PhantomWebRTCTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module (a
# Windows plugin exports nothing).
add_dependencies(PhantomWebRTCTest PhantomWebRTC)

ph_gtest_discover_tests(PhantomWebRTCTest)
