add_executable(PhantomPythonTest ${CMAKE_CURRENT_SOURCE_DIR}/PhantomPythonTest.cpp)
add_dependencies(PhantomPythonTest PhantomPython)

target_link_libraries(PhantomPythonTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhantomPythonTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhantomPythonTest)
