add_executable(PhantomAudioUnitTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomAudioUnitTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhAudioUnitFormat.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhAudioUnitView.cpp
)

# Source properties are per directory: the plugin's own say the same in its.
set_source_files_properties(
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomAudioUnitTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhAudioUnitView.cpp
    PROPERTIES COMPILE_OPTIONS "-xobjective-c++;-fobjc-arc")

target_include_directories(PhantomAudioUnitTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomAudioUnitTest PRIVATE PhEngine GTest::gtest GTest::gtest_main
    "-framework AudioToolbox" "-framework CoreAudioKit" "-framework AppKit")

set_target_properties(PhantomAudioUnitTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhantomAudioUnitTest)
