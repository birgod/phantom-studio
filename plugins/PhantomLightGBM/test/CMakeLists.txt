add_executable(PhantomLightGBMTest ${CMAKE_CURRENT_SOURCE_DIR}/PhantomLightGBMTest.cpp)

target_include_directories(PhantomLightGBMTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
)

target_link_libraries(PhantomLightGBMTest PRIVATE
    PhantomLightGBM
    PhEngine
    LightGBM::LightGBM
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhantomLightGBMTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhantomLightGBMTest)
