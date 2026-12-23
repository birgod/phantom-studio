add_executable(PhantomStreamingTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomHlsTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomMovieFileTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomStreamingTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhAmf0.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhCanvasEncoder.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhCmafMuxer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhEncodedOutputTarget.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhHlsEncoder.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhHlsServer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhHlsStream.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhMovieFile.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhMovieFileOutputResource.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhMovieFileOutputTarget.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhMovieFileReport.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhMovieFileWriter.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhMp4MovieCodec.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhRtmpConnection.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhRtmpIngest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhRtmpPublisher.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhRtmpServer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhRtspServer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhRtspStream.cpp
)

target_include_directories(PhantomStreamingTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomStreamingTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhantomStreamingTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module (a
# Windows plugin exports nothing).
add_dependencies(PhantomStreamingTest PhantomStreaming)

ph_gtest_discover_tests(PhantomStreamingTest)
