add_executable(PhantomPythonTest ${CMAKE_CURRENT_SOURCE_DIR}/PhantomPythonTest.cpp)
add_dependencies(PhantomPythonTest PhantomPython)

target_link_libraries(PhantomPythonTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhantomPythonTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhantomPythonTest)

# PythonSettings is read as the plugin starts: an engine with it set is a
# process of its own.
add_executable(PhPythonInstallationTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhPythonInstallationTest.cpp)
add_dependencies(PhPythonInstallationTest PhantomPython)
target_link_libraries(PhPythonInstallationTest PRIVATE
    PhEngine GTest::gtest GTest::gtest_main)
target_compile_definitions(PhPythonInstallationTest PRIVATE
    PH_PYTHON_VERSION="${Python_VERSION_MAJOR}.${Python_VERSION_MINOR}")
set_target_properties(PhPythonInstallationTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhPythonInstallationTest)
