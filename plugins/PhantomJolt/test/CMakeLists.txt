add_executable(PhantomJoltTest ${CMAKE_CURRENT_SOURCE_DIR}/PhantomJoltTest.cpp)

target_include_directories(PhantomJoltTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
)

# Jolt's -mavx2 does not match the shared precompiled header.
set_target_properties(PhantomJoltTest PROPERTIES PH_NO_SHARED_PCH ON)

target_link_libraries(PhantomJoltTest PRIVATE
    PhantomJolt
    PhEngine
    Jolt::Jolt
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhantomJoltTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhantomJoltTest)
