add_executable(PhantomHapTest ${CMAKE_CURRENT_SOURCE_DIR}/PhantomHapTest.cpp)

target_include_directories(PhantomHapTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
)

target_link_libraries(PhantomHapTest PRIVATE
    PhantomHap
    PhEngine
    hap
    avbridge
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhantomHapTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhantomHapTest)
