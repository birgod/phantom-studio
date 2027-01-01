add_executable(PhantomAlembicTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomAlembicTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhAlembicArchive.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhAlembicCodec.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhAlembicShape.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhAlembicStreams.cpp
)

target_include_directories(PhantomAlembicTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src)
set_target_properties(PhantomAlembicTest PROPERTIES PH_NO_SHARED_PCH ON)

target_link_libraries(PhantomAlembicTest PRIVATE
    PhEngine Alembic::Alembic GTest::gtest GTest::gtest_main)

set_target_properties(PhantomAlembicTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the codec rather than linking the module (a Windows plugin
# exports nothing). Built with it, so it cannot pass against code the module
# does not contain.
add_dependencies(PhantomAlembicTest PhantomAlembic)

ph_gtest_discover_tests(PhantomAlembicTest)
