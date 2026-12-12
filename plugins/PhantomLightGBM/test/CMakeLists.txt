file(GLOB PH_LIGHTGBM_PLUGIN_SOURCES CONFIGURE_DEPENDS
     ${CMAKE_CURRENT_SOURCE_DIR}/../src/*.cpp)

# The plugin's sources rather than its module: a plugin module on Windows
# exports nothing to link against.
add_executable(PhantomLightGBMTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomLightGBMTest.cpp
    ${PH_LIGHTGBM_PLUGIN_SOURCES}
)

target_include_directories(PhantomLightGBMTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
)

target_link_libraries(PhantomLightGBMTest PRIVATE
    PhEngine
    LightGBM::LightGBM
    GTest::gtest
    GTest::gtest_main
)

# Built with it, so the test cannot pass against code the module does not
# contain.
add_dependencies(PhantomLightGBMTest PhantomLightGBM)

set_target_properties(PhantomLightGBMTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhantomLightGBMTest)
