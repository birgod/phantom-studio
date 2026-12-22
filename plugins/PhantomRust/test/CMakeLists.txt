# The project class itself, for what is decided without a toolchain.
add_executable(PhantomRustTest ${CMAKE_CURRENT_SOURCE_DIR}/PhantomRustTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhRustProject.cpp)
target_include_directories(PhantomRustTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
add_dependencies(PhantomRustTest PhantomRust)
target_compile_definitions(PhantomRustTest PRIVATE PH_CARGO="${CARGO_EXECUTABLE}")

target_link_libraries(PhantomRustTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhantomRustTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhantomRustTest)

# The crate's own tests: the half of the boundary that runs inside a script.
add_test(NAME PhantomRustCrateTest
    COMMAND ${CARGO_EXECUTABLE} test --offline --lib --quiet
        --manifest-path ${CMAKE_CURRENT_SOURCE_DIR}/../crate/phantom/Cargo.toml)
set_tests_properties(PhantomRustCrateTest PROPERTIES
    ENVIRONMENT "CARGO_TARGET_DIR=${CMAKE_CURRENT_BINARY_DIR}/crate")
