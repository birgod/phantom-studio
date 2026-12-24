add_executable(PhantomOpenImageIOTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomOpenImageIOTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhOpenImageIOCodec.cpp
)

target_include_directories(PhantomOpenImageIOTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomOpenImageIOTest PRIVATE
    PhEngine OpenImageIO::OpenImageIO GTest::gtest GTest::gtest_main)

set_target_properties(PhantomOpenImageIOTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the codec rather than linking the module (a Windows plugin
# exports nothing). Built with it, so it cannot pass against code the module
# does not contain.
add_dependencies(PhantomOpenImageIOTest PhantomOpenImageIO)

ph_gtest_discover_tests(PhantomOpenImageIOTest)
