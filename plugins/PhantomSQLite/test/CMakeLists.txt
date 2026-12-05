add_executable(PhantomSQLiteTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomSQLiteTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhSqliteProvider.cpp
)

target_include_directories(PhantomSQLiteTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomSQLiteTest PRIVATE PhEngine GTest::gtest GTest::gtest_main
    SQLite::SQLite3)

set_target_properties(PhantomSQLiteTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module (a
# Windows plugin exports nothing).
add_dependencies(PhantomSQLiteTest PhantomSQLite)

ph_gtest_discover_tests(PhantomSQLiteTest)
