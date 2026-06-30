add_executable(PhantomPCLTest ${CMAKE_CURRENT_SOURCE_DIR}/PhantomPCLTest.cpp)

target_link_libraries(PhantomPCLTest PRIVATE PhantomPCL PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhantomPCLTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhantomPCLTest)
