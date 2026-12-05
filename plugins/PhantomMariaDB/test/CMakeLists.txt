add_executable(PhantomMariaDBTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomMariaDBTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhMariaDbProvider.cpp
)

target_include_directories(PhantomMariaDBTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomMariaDBTest PRIVATE PhEngine GTest::gtest GTest::gtest_main
    mariadb-connector-c::mariadb-connector-c)

set_target_properties(PhantomMariaDBTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module (a
# Windows plugin exports nothing).
add_dependencies(PhantomMariaDBTest PhantomMariaDB)

ph_gtest_discover_tests(PhantomMariaDBTest)
