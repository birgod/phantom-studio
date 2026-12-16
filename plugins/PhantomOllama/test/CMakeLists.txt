add_executable(PhantomOllamaTest
    PhOllamaProtocolTest.cpp
    PhOllamaTest.cpp
    ../src/PhOllamaModelNodes.cpp
    ../src/PhOllamaProtocol.cpp
    ../src/PhOllamaProvider.cpp
    ../src/PhOllamaSettings.cpp
)

target_include_directories(PhantomOllamaTest PRIVATE ../src)
target_link_libraries(PhantomOllamaTest PRIVATE
    PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhantomOllamaTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
add_dependencies(PhantomOllamaTest PhantomOllama)
ph_gtest_discover_tests(PhantomOllamaTest)
