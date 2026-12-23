# A plugin to run. On macOS they come as bundles.
set(clap_dir "${CMAKE_CURRENT_BINARY_DIR}/clap")
add_library(PhTestClap MODULE TestClap.cpp)
target_link_libraries(PhTestClap PRIVATE clap::clap)
set_target_properties(PhTestClap PROPERTIES
    PREFIX ""
    SUFFIX ".clap"
    BUNDLE ON
    BUNDLE_EXTENSION clap
    LIBRARY_OUTPUT_DIRECTORY "${clap_dir}/$<0:>"
    RUNTIME_OUTPUT_DIRECTORY "${clap_dir}/$<0:>"
)
if(APPLE)
    set_target_properties(PhTestClap PROPERTIES SUFFIX "")
endif()

add_executable(PhantomCLAPTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomCLAPTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhClapFormat.cpp
)

target_include_directories(PhantomCLAPTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
target_compile_definitions(PhantomCLAPTest PRIVATE PH_TEST_CLAP_DIR="${clap_dir}")

target_link_libraries(PhantomCLAPTest PRIVATE PhEngine GTest::gtest GTest::gtest_main clap::clap)

set_target_properties(PhantomCLAPTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module (a
# Windows plugin exports nothing).
add_dependencies(PhantomCLAPTest PhantomCLAP PhTestClap)
# Looks into plugins for it.
add_dependencies(PhantomCLAPTest PhantomRuntime)

ph_gtest_discover_tests(PhantomCLAPTest)
