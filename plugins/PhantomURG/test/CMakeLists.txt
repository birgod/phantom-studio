add_executable(PhantomURGTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomURGTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhUrgResource.cpp
)

target_include_directories(PhantomURGTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomURGTest PRIVATE
    PhEngine
    urg_library::urg_library
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhantomURGTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhantomURGTest)
