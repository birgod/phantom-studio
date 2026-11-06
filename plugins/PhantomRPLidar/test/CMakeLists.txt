add_executable(PhantomRPLidarTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomRPLidarTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhRPLidarResource.cpp
)

target_include_directories(PhantomRPLidarTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomRPLidarTest PRIVATE
    PhEngine
    rplidar_sdk::rplidar_sdk
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhantomRPLidarTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the module's sources rather than linking the module, so
# without this it could pass against code the shipped module does not contain.
add_dependencies(PhantomRPLidarTest PhantomRPLidar)

ph_gtest_discover_tests(PhantomRPLidarTest)
