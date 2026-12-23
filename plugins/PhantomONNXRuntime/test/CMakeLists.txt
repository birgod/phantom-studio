# Windows plugin modules export nothing, so the test compiles the backend's
# sources itself instead of linking the module.
add_executable(PhantomONNXRuntimeTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomONNXRuntimeTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhOnnxBackend.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhOnnxSession.cpp
)

target_include_directories(PhantomONNXRuntimeTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
)

target_link_libraries(PhantomONNXRuntimeTest PRIVATE
    PhEngine
    onnxruntime::onnxruntime
    GTest::gtest
    GTest::gtest_main
)

# Which ONNX Runtime it runs against, as the package itself says.
target_compile_definitions(PhantomONNXRuntimeTest PRIVATE
    PH_TEST_ONNXRUNTIME_DEVICE="${ONNXRUNTIME_DEVICE}")

set_target_properties(PhantomONNXRuntimeTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the backend's sources rather than linking the module, so
# without this it could pass against code the shipped module does not contain.
add_dependencies(PhantomONNXRuntimeTest PhantomONNXRuntime)

ph_gtest_discover_tests(PhantomONNXRuntimeTest)
