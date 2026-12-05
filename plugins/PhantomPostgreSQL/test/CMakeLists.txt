add_executable(PhantomPostgreSQLTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomPostgreSQLTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPostgresProvider.cpp
)

target_include_directories(PhantomPostgreSQLTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomPostgreSQLTest PRIVATE PhEngine GTest::gtest GTest::gtest_main
    PostgreSQL::PostgreSQL)

set_target_properties(PhantomPostgreSQLTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module (a
# Windows plugin exports nothing).
add_dependencies(PhantomPostgreSQLTest PhantomPostgreSQL)

ph_gtest_discover_tests(PhantomPostgreSQLTest)
