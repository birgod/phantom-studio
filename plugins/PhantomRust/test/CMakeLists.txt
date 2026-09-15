add_executable(PhantomRustTest ${CMAKE_CURRENT_SOURCE_DIR}/PhantomRustTest.cpp)
add_dependencies(PhantomRustTest PhantomRust)

target_link_libraries(PhantomRustTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhantomRustTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhantomRustTest)
