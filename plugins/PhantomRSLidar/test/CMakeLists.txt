add_executable(PhantomRSLidarTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomRSLidarTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhRSLidarResource.cpp
)

target_include_directories(PhantomRSLidarTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src)

# The same switches as the module: they change what rs_driver's headers are.
target_compile_definitions(PhantomRSLidarTest PRIVATE
    ${PH_RSLIDAR_DEFINITIONS})

target_link_libraries(PhantomRSLidarTest PRIVATE
    PhEngine
    rs_driver::rs_driver
    libpcap::libpcap
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhantomRSLidarTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the module's sources rather than linking the module, so
# without this it could pass against code the shipped module does not contain.
add_dependencies(PhantomRSLidarTest PhantomRSLidar)

# The network test listens on fixed ports.
ph_gtest_discover_tests(PhantomRSLidarTest PROPERTIES RUN_SERIAL TRUE)
