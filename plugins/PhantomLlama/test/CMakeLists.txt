add_executable(PhantomLlamaTest ${CMAKE_CURRENT_SOURCE_DIR}/PhantomLlamaTest.cpp)

target_include_directories(PhantomLlamaTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
)

target_link_libraries(PhantomLlamaTest PRIVATE
    PhantomLlama
    PhEngine
    llama
    llama-common
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhantomLlamaTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhantomLlamaTest)
