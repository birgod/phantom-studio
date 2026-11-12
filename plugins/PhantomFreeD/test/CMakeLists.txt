add_executable(PhantomFreeDTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomFreeDTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhFreeD.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhFreeDReceiverResource.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhFreeDSenderComponent3d.cpp
)

target_include_directories(PhantomFreeDTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomFreeDTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhantomFreeDTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module (a
# Windows plugin exports nothing).
add_dependencies(PhantomFreeDTest PhantomFreeD)

ph_gtest_discover_tests(PhantomFreeDTest)
