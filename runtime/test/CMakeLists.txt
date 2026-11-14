add_executable(PhRuntimeTest ${CMAKE_CURRENT_SOURCE_DIR}/PhRuntimeTest.cpp)
target_link_libraries(PhRuntimeTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhRuntimeTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
# Runs the runtime it is testing.
add_dependencies(PhRuntimeTest PhantomRuntime)
ph_gtest_discover_tests(PhRuntimeTest)
