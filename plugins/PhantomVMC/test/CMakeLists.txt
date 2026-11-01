add_executable(PhantomVMCTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomVMCTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhVmcPerformer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhVmcReceiverResource.cpp
)

target_include_directories(PhantomVMCTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomVMCTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhantomVMCTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module (a
# Windows plugin exports nothing).
add_dependencies(PhantomVMCTest PhantomVMC)

ph_gtest_discover_tests(PhantomVMCTest)
