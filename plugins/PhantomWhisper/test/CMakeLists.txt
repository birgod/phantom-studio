add_executable(PhantomWhisperTest ${CMAKE_CURRENT_SOURCE_DIR}/PhantomWhisperTest.cpp)

target_include_directories(PhantomWhisperTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
)

target_link_libraries(PhantomWhisperTest PRIVATE
    PhantomWhisper
    PhEngine
    whisper-cpp::whisper-cpp
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhantomWhisperTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhantomWhisperTest)
