foreach(TEST PhExportedAppTest PhInstallerTest PhPackagingTest PhPluginInstallsTest PhProjectPackTest)
    add_executable(${TEST} ${CMAKE_CURRENT_SOURCE_DIR}/${TEST}.cpp)
    target_link_libraries(${TEST} PRIVATE PhEngine GTest::gtest GTest::gtest_main)
    set_target_properties(${TEST} PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
        RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
        PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    )
    ph_gtest_discover_tests(${TEST})
endforeach()
