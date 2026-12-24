add_executable(PhantomOpenColorIOTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomOpenColorIOTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhOpenColorIOLutCodec.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhOpenColorIOProvider.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhOpenColorIOSettings.cpp
)

target_include_directories(PhantomOpenColorIOTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomOpenColorIOTest PRIVATE
    PhEngine OpenColorIO::OpenColorIO GTest::gtest GTest::gtest_main)

set_target_properties(PhantomOpenColorIOTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the sources rather than linking the module (a Windows
# plugin exports nothing). Built with it, so it cannot pass against code the
# module does not contain.
add_dependencies(PhantomOpenColorIOTest PhantomOpenColorIO)

ph_gtest_discover_tests(PhantomOpenColorIOTest)
