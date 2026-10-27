add_executable(PhantomLogicalAccessTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomLogicalAccessTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhLogicalAccessProvider.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhLogicalAccessReader.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhLogicalAccessReaderResource.cpp
)

target_include_directories(PhantomLogicalAccessTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src)

# Where the CMakeLists copied LLA's dlopen-ed backends. The test asserts that
# this is where LLA actually finds them.
target_compile_definitions(PhantomLogicalAccessTest PRIVATE
    PH_LLA_BACKEND_DIR="${PH_LLA_BACKEND_DIR}")

target_link_libraries(PhantomLogicalAccessTest PRIVATE
    PhEngine
    logicalaccess::core
    logicalaccess::mifarecards
    logicalaccess::mifareultralightcards
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhantomLogicalAccessTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The bundled backends have to be in place before the first test runs.
add_dependencies(PhantomLogicalAccessTest PhantomLogicalAccess)

ph_gtest_discover_tests(PhantomLogicalAccessTest)
