add_executable(PhantomDimeTest ${CMAKE_CURRENT_SOURCE_DIR}/PhantomDimeTest.cpp)

target_link_libraries(PhantomDimeTest PRIVATE
    PhantomDime
    PhEngine
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhantomDimeTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhantomDimeTest)
