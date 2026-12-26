add_executable(PhantomRTTrPTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomRTTrPTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhRttrpm.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhRttrpmTrackerNode.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhRttrpmReceiverResource.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhRttrpmTracking.cpp
)

target_include_directories(PhantomRTTrPTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomRTTrPTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhantomRTTrPTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module (a
# Windows plugin exports nothing).
add_dependencies(PhantomRTTrPTest PhantomRTTrP)

ph_gtest_discover_tests(PhantomRTTrPTest)
