add_executable(PhantomVOICEVOXTest
    PhVoicevoxTest.cpp
    PhVoicevoxCoreTest.cpp
    PhVoicevoxStreamTest.cpp
    ../src/PhVoicevoxCore.cpp
    ../src/PhVoicevoxCoreRuntime.cpp
    ../src/PhVoicevoxApi.cpp
    ../src/PhVoicevoxModelResource.cpp
    ../src/PhVoicevoxQuery.cpp
    ../src/PhVoicevoxSettings.cpp
    ../src/PhVoicevoxSpeakers.cpp
    ../src/PhVoicevoxStream.cpp
    ../src/PhVoicevoxVoiceNodes.cpp
)

target_include_directories(PhantomVOICEVOXTest PRIVATE ../src)
target_link_libraries(PhantomVOICEVOXTest PRIVATE
    PhEngine PhVoicevoxCoreLibrary GTest::gtest GTest::gtest_main)
# The dictionary and the runtime as conan unpacked them: the bundle's copies
# are made after the plugin links, and a test reads the same files.
target_compile_definitions(PhantomVOICEVOXTest PRIVATE
    PH_TEST_OPEN_JTALK_DIC="${OPEN_JTALK_DIC_DIR}/open_jtalk_dic_utf_8-1.11"
    PH_TEST_VOICEVOX_ONNXRUNTIME="${VOICEVOX_ONNXRUNTIME_DIR}/lib")
set_target_properties(PhantomVOICEVOXTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
add_dependencies(PhantomVOICEVOXTest PhantomVOICEVOX)
ph_gtest_discover_tests(PhantomVOICEVOXTest)

add_executable(PhantomVOICEVOXReloadTest PhVoicevoxReloadTest.cpp)
target_link_libraries(PhantomVOICEVOXReloadTest PRIVATE
    PhEngine GTest::gtest GTest::gtest_main)
target_compile_definitions(PhantomVOICEVOXReloadTest PRIVATE
    PH_TEST_VOICEVOX_BUNDLE="${PH_PLUGIN_DIR}/VOICEVOX")
set_target_properties(PhantomVOICEVOXReloadTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
add_dependencies(PhantomVOICEVOXReloadTest PhantomVOICEVOX)
ph_gtest_discover_tests(PhantomVOICEVOXReloadTest)
