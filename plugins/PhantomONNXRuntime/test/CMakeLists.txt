add_executable(PhantomONNXRuntimeTest ${CMAKE_CURRENT_SOURCE_DIR}/PhantomONNXRuntimeTest.cpp)

target_include_directories(PhantomONNXRuntimeTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
)

target_link_libraries(PhantomONNXRuntimeTest PRIVATE
    PhantomONNXRuntime
    PhEngine
    onnxruntime::onnxruntime
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhantomONNXRuntimeTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhantomONNXRuntimeTest)
