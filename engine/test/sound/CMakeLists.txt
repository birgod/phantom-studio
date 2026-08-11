add_executable(PhSoundBackendTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSoundBackendTest.cpp)

target_link_libraries(PhSoundBackendTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSoundBackendTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSoundBackendTest)
