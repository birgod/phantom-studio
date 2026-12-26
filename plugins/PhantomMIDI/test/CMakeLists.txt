add_executable(PhantomMIDITest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomMIDITest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhMidi.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhMidiClock.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhMidiDeviceResource.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhMidiNodes.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhMidiNoteNodes.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhMidiPorts.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhMidiRecording.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhMidiTimecode.cpp
)

target_include_directories(PhantomMIDITest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomMIDITest PRIVATE PhEngine GTest::gtest GTest::gtest_main
    RtMidi::rtmidi)

set_target_properties(PhantomMIDITest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    BUILD_RPATH "${PH_MIDI_RPATH}"
)

# The test compiles the plugin's sources rather than linking the module (a
# Windows plugin exports nothing).
add_dependencies(PhantomMIDITest PhantomMIDI)

ph_gtest_discover_tests(PhantomMIDITest)
