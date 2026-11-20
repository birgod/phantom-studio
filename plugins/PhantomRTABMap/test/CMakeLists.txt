add_executable(PhantomRTABMapTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomRTABMapTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhRtabmapSlam.cpp
)

target_include_directories(PhantomRTABMapTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
)

target_link_libraries(PhantomRTABMapTest PRIVATE
    PhEngine rtabmap::rtabmap GTest::gtest GTest::gtest_main)

set_target_properties(PhantomRTABMapTest PROPERTIES
    # PCL's -mcrc32 does not match the shared precompiled header.
    PH_NO_SHARED_PCH ON
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module: a
# Windows DLL exports nothing it does not declare, and the plugin declares
# nothing. This keeps the test from passing against a stale module.
add_dependencies(PhantomRTABMapTest PhantomRTABMap)

ph_gtest_discover_tests(PhantomRTABMapTest)
