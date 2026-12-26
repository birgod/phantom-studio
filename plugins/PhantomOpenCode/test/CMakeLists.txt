add_executable(PhantomOpenCodeTest
    PhOpenCodeAgentTest.cpp
    ../src/PhOpenCodeAgent.cpp
    ../src/PhOpenCodeModelNode.cpp
    ../src/PhOpenCodeProvider.cpp
)

target_include_directories(PhantomOpenCodeTest PRIVATE ../src)
target_link_libraries(PhantomOpenCodeTest PRIVATE
    PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhantomOpenCodeTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
add_dependencies(PhantomOpenCodeTest PhantomOpenCode)
ph_gtest_discover_tests(PhantomOpenCodeTest)
# Its stand-in for OpenCode is a Python script.
ph_test_use_python(PhantomOpenCodeTest)
