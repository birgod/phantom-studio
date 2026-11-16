add_executable(PhSimdTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSimdTest.cpp)
target_link_libraries(PhSimdTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhSimdTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhSimdTest)
# Its plain reference loop must not be fused either (see engine/CMakeLists.txt).
if(NOT MSVC)
    target_compile_options(PhSimdTest PRIVATE -ffp-contract=off)
endif()
