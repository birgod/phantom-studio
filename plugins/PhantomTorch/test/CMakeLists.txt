file(GLOB PH_TORCH_PLUGIN_SOURCES CONFIGURE_DEPENDS
     ${CMAKE_CURRENT_SOURCE_DIR}/../src/*.cpp)

# The plugin's sources rather than its module: a plugin module on Windows
# exports nothing to link against.
add_executable(PhantomTorchTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomTorchTest.cpp
    ${PH_TORCH_PLUGIN_SOURCES}
)

target_include_directories(PhantomTorchTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
)

target_link_libraries(PhantomTorchTest PRIVATE
    PhEngine
    Torch::Torch
    GTest::gtest
    GTest::gtest_main
)

# Built with it, so the test cannot pass against code the module does not
# contain.
add_dependencies(PhantomTorchTest PhantomTorch)

set_target_properties(PhantomTorchTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhantomTorchTest)
