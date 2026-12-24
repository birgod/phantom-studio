add_executable(PhantomOpenCASCADETest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomOpenCASCADETest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhStepCache.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhStepCodec.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhStepReader.cpp
)

target_include_directories(PhantomOpenCASCADETest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomOpenCASCADETest PRIVATE
    PhEngine OpenCASCADE::OpenCASCADE GTest::gtest GTest::gtest_main)

set_target_properties(PhantomOpenCASCADETest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module (a
# Windows plugin exports nothing).
add_dependencies(PhantomOpenCASCADETest PhantomOpenCASCADE)

ph_gtest_discover_tests(PhantomOpenCASCADETest)
