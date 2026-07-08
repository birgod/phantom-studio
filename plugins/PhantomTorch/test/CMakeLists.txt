add_executable(PhantomTorchTest ${CMAKE_CURRENT_SOURCE_DIR}/PhantomTorchTest.cpp)

target_include_directories(PhantomTorchTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
)

target_link_libraries(PhantomTorchTest PRIVATE
    PhantomTorch
    PhEngine
    Torch::Torch
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhantomTorchTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhantomTorchTest)
