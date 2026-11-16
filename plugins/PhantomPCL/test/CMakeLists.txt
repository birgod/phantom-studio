add_executable(PhantomPCLTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomPCLTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPclPointCloud.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPclPointCloudCodec.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPclVoxelDownsampleNode.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPclSegmentation.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPclAsyncNode.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPclRegionGrowingNode.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPclSupervoxelNode.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPclMinCutNode.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPclParticleTrackerNode.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPclRegistration.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPclAlignNode.cpp
)

target_include_directories(PhantomPCLTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
)

target_link_libraries(PhantomPCLTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

# The same PCL target the plugin found (see ../CMakeLists.txt).
if(TARGET pcl::pcl)
    target_link_libraries(PhantomPCLTest PRIVATE pcl::pcl)
elseif(TARGET PCL::PCL)
    target_link_libraries(PhantomPCLTest PRIVATE PCL::PCL)
else()
    target_include_directories(PhantomPCLTest PRIVATE ${PCL_INCLUDE_DIRS})
    target_link_libraries(PhantomPCLTest PRIVATE ${PCL_LIBRARIES})
    target_compile_definitions(PhantomPCLTest PRIVATE ${PCL_DEFINITIONS})
endif()

set_target_properties(PhantomPCLTest PROPERTIES
    # PCL's -mcrc32 does not match the shared precompiled header.
    PH_NO_SHARED_PCH ON
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module: a
# Windows DLL exports nothing it does not declare, and the plugin declares
# nothing. This keeps the test from passing against a stale module.
add_dependencies(PhantomPCLTest PhantomPCL)

ph_gtest_discover_tests(PhantomPCLTest)
