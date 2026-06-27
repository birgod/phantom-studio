add_executable(PhantomOpenCVTest ${CMAKE_CURRENT_SOURCE_DIR}/PhantomOpenCVTest.cpp)

target_include_directories(PhantomOpenCVTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
)

target_link_libraries(PhantomOpenCVTest PRIVATE
    PhantomOpenCV
    PhEngine
    opencv::opencv
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhantomOpenCVTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhantomOpenCVTest)
