add_executable(PhantomOpenVDBTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomOpenVDBTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhOpenVdbExportTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhOpenVdbCodec.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhOpenVdbSceneExporter.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhOpenVdbSmoke.cpp
)

target_include_directories(PhantomOpenVDBTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src)
set_target_properties(PhantomOpenVDBTest PROPERTIES PH_NO_SHARED_PCH ON)
if(MSVC)
    target_compile_options(PhantomOpenVDBTest PRIVATE /bigobj)
endif()

target_link_libraries(PhantomOpenVDBTest PRIVATE
    PhEngine OpenVDB::openvdb GTest::gtest GTest::gtest_main)

set_target_properties(PhantomOpenVDBTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the sources rather than linking the module (a Windows plugin
# exports nothing). Built with it, so it cannot pass against code the module
# does not contain.
add_dependencies(PhantomOpenVDBTest PhantomOpenVDB)

ph_gtest_discover_tests(PhantomOpenVDBTest)
