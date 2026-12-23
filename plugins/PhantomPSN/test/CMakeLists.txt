add_executable(PhantomPSNTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomPSNTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPsn.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPsnNodes.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPsnReceiverResource.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPsnSenderResource.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPsnTrackerComponent3d.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPsnTracking.cpp
)

target_include_directories(PhantomPSNTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomPSNTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhantomPSNTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module (a
# Windows plugin exports nothing).
add_dependencies(PhantomPSNTest PhantomPSN)

ph_gtest_discover_tests(PhantomPSNTest)
