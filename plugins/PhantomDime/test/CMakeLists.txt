add_executable(PhantomDimeTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomDimeTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhDimeCodec.cpp
)

target_include_directories(PhantomDimeTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomDimeTest PRIVATE PhEngine dime::dime GTest::gtest GTest::gtest_main)

set_target_properties(PhantomDimeTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module (a
# Windows plugin exports nothing).
add_dependencies(PhantomDimeTest PhantomDime)

ph_gtest_discover_tests(PhantomDimeTest)
