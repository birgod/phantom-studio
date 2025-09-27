add_executable(PhVariantTest ${CMAKE_CURRENT_SOURCE_DIR}/PhVariantTest.cpp)
add_executable(PhTypeTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTypeTest.cpp)

target_link_libraries(PhVariantTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhTypeTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

target_compile_definitions(PhVariantTest PRIVATE PH_ENGINE_USE_DLL)
target_compile_definitions(PhTypeTest PRIVATE PH_ENGINE_USE_DLL)

set_target_properties(PhVariantTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    PDB_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

set_target_properties(PhTypeTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    PDB_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

include(GoogleTest)
gtest_discover_tests(PhVariantTest)
gtest_discover_tests(PhTypeTest)
