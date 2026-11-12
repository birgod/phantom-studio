add_executable(PhantomVISCATest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomVISCATest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhVisca.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhViscaCameraResource.cpp
)

target_include_directories(PhantomVISCATest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomVISCATest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhantomVISCATest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module (a
# Windows plugin exports nothing).
add_dependencies(PhantomVISCATest PhantomVISCA)

ph_gtest_discover_tests(PhantomVISCATest)
