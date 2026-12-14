add_executable(PhantomDotNetTest ${CMAKE_CURRENT_SOURCE_DIR}/PhantomDotNetTest.cpp)
add_dependencies(PhantomDotNetTest PhantomDotNet)

target_link_libraries(PhantomDotNetTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
# Packs the NuGet package the package test restores.
target_compile_definitions(PhantomDotNetTest
    PRIVATE PH_DOTNET_CLI="${DOTNET_EXECUTABLE}")

set_target_properties(PhantomDotNetTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhantomDotNetTest)
