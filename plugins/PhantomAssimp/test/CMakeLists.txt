add_executable(PhantomAssimpTest ${CMAKE_CURRENT_SOURCE_DIR}/PhantomAssimpTest.cpp)

target_link_libraries(PhantomAssimpTest PRIVATE
    PhantomAssimp
    PhEngine
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhantomAssimpTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhantomAssimpTest)
