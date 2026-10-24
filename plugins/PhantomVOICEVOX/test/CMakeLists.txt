add_executable(PhantomVOICEVOXTest
    PhVoicevoxTest.cpp
    ../src/PhVoicevoxQuery.cpp
    ../src/PhVoicevoxEngineProvider.cpp
    ../src/PhVoicevoxSettings.cpp
)

target_include_directories(PhantomVOICEVOXTest PRIVATE ../src)
target_link_libraries(PhantomVOICEVOXTest PRIVATE
    PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhantomVOICEVOXTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
add_dependencies(PhantomVOICEVOXTest PhantomVOICEVOX)
ph_gtest_discover_tests(PhantomVOICEVOXTest)
