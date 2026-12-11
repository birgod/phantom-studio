file(GLOB PH_LLAMA_PLUGIN_SOURCES CONFIGURE_DEPENDS
     ${CMAKE_CURRENT_SOURCE_DIR}/../src/*.cpp)

# The plugin's sources rather than its module: a plugin module on Windows
# exports nothing to link against.
add_executable(PhantomLlamaTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomLlamaTest.cpp
    ${PH_LLAMA_PLUGIN_SOURCES}
)

target_include_directories(PhantomLlamaTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
)

target_link_libraries(PhantomLlamaTest PRIVATE
    PhEngine
    llama
    llama-common
    GTest::gtest
    GTest::gtest_main
)

# Built with it, so the test cannot pass against code the module does not
# contain.
add_dependencies(PhantomLlamaTest PhantomLlama)

set_target_properties(PhantomLlamaTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhantomLlamaTest)
