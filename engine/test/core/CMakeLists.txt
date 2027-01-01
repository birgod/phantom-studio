add_executable(PhPictureCompressionTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPictureCompressionTest.cpp)
target_link_libraries(PhPictureCompressionTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhPictureCompressionTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhPictureCompressionTest)

add_executable(PhVariantTest ${CMAKE_CURRENT_SOURCE_DIR}/PhVariantTest.cpp)
add_executable(PhTypeTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTypeTest.cpp)
add_executable(PhTypeLineageTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTypeLineageTest.cpp)
add_executable(PhCodecRegistryTest ${CMAKE_CURRENT_SOURCE_DIR}/PhCodecRegistryTest.cpp)
add_executable(PhObjectTest ${CMAKE_CURRENT_SOURCE_DIR}/PhObjectTest.cpp)
add_executable(PhImageTest ${CMAKE_CURRENT_SOURCE_DIR}/PhImageTest.cpp)
add_executable(PhImageOpsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhImageOpsTest.cpp)
add_executable(PhYuvConversionTest ${CMAKE_CURRENT_SOURCE_DIR}/PhYuvConversionTest.cpp)
add_executable(PhColorSpaceTest ${CMAKE_CURRENT_SOURCE_DIR}/PhColorSpaceTest.cpp)
add_executable(PhBlockCompressionTest ${CMAKE_CURRENT_SOURCE_DIR}/PhBlockCompressionTest.cpp)
add_executable(PhBase64Test ${CMAKE_CURRENT_SOURCE_DIR}/PhBase64Test.cpp)
add_executable(PhStringTest ${CMAKE_CURRENT_SOURCE_DIR}/PhStringTest.cpp)
add_executable(PhLogTest ${CMAKE_CURRENT_SOURCE_DIR}/PhLogTest.cpp)
add_executable(PhPluginServerTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPluginServerTest.cpp)

target_link_libraries(PhVariantTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhTypeTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhTypeLineageTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhCodecRegistryTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhObjectTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhImageTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhImageOpsTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhYuvConversionTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhColorSpaceTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhBlockCompressionTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhBase64Test PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhStringTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhLogTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
# miniz writes the archives the install tests unpack.
target_link_libraries(PhPluginServerTest PRIVATE PhEngine miniz::miniz
    GTest::gtest GTest::gtest_main)

set_target_properties(PhVariantTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhTypeTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhTypeLineageTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhCodecRegistryTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhObjectTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhImageTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhImageOpsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhYuvConversionTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhColorSpaceTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhBlockCompressionTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhBase64Test PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhStringTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
set_target_properties(PhLogTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhPluginServerTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhVariantTest)
ph_gtest_discover_tests(PhTypeTest)
ph_gtest_discover_tests(PhTypeLineageTest)
ph_gtest_discover_tests(PhCodecRegistryTest)
ph_gtest_discover_tests(PhObjectTest)
ph_gtest_discover_tests(PhImageTest)
ph_gtest_discover_tests(PhImageOpsTest)
ph_gtest_discover_tests(PhYuvConversionTest)
ph_gtest_discover_tests(PhColorSpaceTest)
ph_gtest_discover_tests(PhBlockCompressionTest)
ph_gtest_discover_tests(PhBase64Test)
ph_gtest_discover_tests(PhStringTest)
ph_gtest_discover_tests(PhLogTest)
ph_gtest_discover_tests(PhPluginServerTest)

# Two real plugin bundles for PhPluginServerTest to discover and load: TestA
# initializes, TestB fails. Built by hand rather than through ph_add_plugin so
# the test exercises the manifest and bundle layout on their own terms -- and so
# a broken ph_add_plugin cannot take the test with it.
set(PH_TEST_PLUGIN_ROOT "${CMAKE_BINARY_DIR}/bin/test-plugins")
ph_platform_tag(PH_TEST_PLATFORM_TAG)

# D is only a module for the bundles the tests write themselves, so it is not
# where the others are discovered.
foreach(TEST_PLUGIN A B C D)
    set(TEST_TARGET PhTestPlugin${TEST_PLUGIN})
    set(TEST_BUNDLE "${PH_TEST_PLUGIN_ROOT}/Test${TEST_PLUGIN}")
    if(TEST_PLUGIN STREQUAL "D")
        set(TEST_BUNDLE "${PH_TEST_PLUGIN_ROOT}/modules/Test${TEST_PLUGIN}")
    endif()

    add_library(${TEST_TARGET} SHARED
        ${CMAKE_CURRENT_SOURCE_DIR}/plugins/${TEST_TARGET}.cpp)
    target_include_directories(${TEST_TARGET} PRIVATE
        ${CMAKE_SOURCE_DIR}/engine/src
        ${CMAKE_BINARY_DIR}/engine/generated) # PhAppVersion.hpp
    set_target_properties(${TEST_TARGET} PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY "${TEST_BUNDLE}/bin/${PH_TEST_PLATFORM_TAG}/$<0:>"
        RUNTIME_OUTPUT_DIRECTORY "${TEST_BUNDLE}/bin/${PH_TEST_PLATFORM_TAG}/$<0:>"
        PDB_OUTPUT_DIRECTORY "${TEST_BUNDLE}/bin/${PH_TEST_PLATFORM_TAG}/$<0:>"
    )

    # file(GENERATE) rather than a POST_BUILD step: it is the one write that
    # can resolve $<TARGET_FILE_NAME> without the module having to exist yet.
    file(GENERATE OUTPUT "${TEST_BUNDLE}/plugin.toml" CONTENT
"[plugin]
id = \"Test${TEST_PLUGIN}\"
version = \"1.0.0\"
api = \"1\"

[[library]]
platform = \"${PH_TEST_PLATFORM_TAG}\"
module = \"bin/${PH_TEST_PLATFORM_TAG}/$<TARGET_FILE_NAME:${TEST_TARGET}>\"
")
endforeach()

# Both register with the engine's reflection.
target_link_libraries(PhTestPluginA PRIVATE PhEngine)
target_link_libraries(PhTestPluginC PRIVATE PhEngine)

add_dependencies(PhPluginServerTest PhTestPluginA PhTestPluginB PhTestPluginC PhTestPluginD)
target_compile_definitions(PhPluginServerTest PRIVATE
    PH_TEST_PLUGIN_DIR="${PH_TEST_PLUGIN_ROOT}"
    PH_TEST_PLATFORM_TAG="${PH_TEST_PLATFORM_TAG}")

add_executable(PhProjectFileTest ${CMAKE_CURRENT_SOURCE_DIR}/PhProjectFileTest.cpp)

target_link_libraries(PhProjectFileTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhProjectFileTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhProjectFileTest)

add_executable(PhPrimitiveMesh3dTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPrimitiveMesh3dTest.cpp)

target_link_libraries(PhPrimitiveMesh3dTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhPrimitiveMesh3dTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhPrimitiveMesh3dTest)

add_executable(PhMeshSimplifyTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMeshSimplifyTest.cpp)

target_link_libraries(PhMeshSimplifyTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhMeshSimplifyTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhMeshSimplifyTest)

add_executable(PhMeshLevelsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMeshLevelsTest.cpp)

target_link_libraries(PhMeshLevelsTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhMeshLevelsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhMeshLevelsTest)
add_executable(PhMeshModifyTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMeshModifyTest.cpp)

target_link_libraries(PhMeshModifyTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhMeshModifyTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhMeshModifyTest)

add_executable(PhBoneWeightsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhBoneWeightsTest.cpp)

target_link_libraries(PhBoneWeightsTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhBoneWeightsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhBoneWeightsTest)

add_executable(PhMeshBooleanTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMeshBooleanTest.cpp)

target_link_libraries(PhMeshBooleanTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhMeshBooleanTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhMeshBooleanTest)

add_executable(PhMeshRebuildTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMeshRebuildTest.cpp)

target_link_libraries(PhMeshRebuildTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhMeshRebuildTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhMeshRebuildTest)

add_executable(PhFurRootsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhFurRootsTest.cpp)

target_link_libraries(PhFurRootsTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhFurRootsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhFurRootsTest)

add_executable(PhPieceBondsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPieceBondsTest.cpp)

target_link_libraries(PhPieceBondsTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhPieceBondsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhPieceBondsTest)

add_executable(PhSoftMeshTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSoftMeshTest.cpp)

target_link_libraries(PhSoftMeshTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSoftMeshTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSoftMeshTest)

add_executable(PhMeshRowsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMeshRowsTest.cpp)

target_link_libraries(PhMeshRowsTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhMeshRowsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhMeshRowsTest)

add_executable(PhMeshExtrudeTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMeshExtrudeTest.cpp)

target_link_libraries(PhMeshExtrudeTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhMeshExtrudeTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhMeshExtrudeTest)

add_executable(PhLatheMesh3dTest ${CMAKE_CURRENT_SOURCE_DIR}/PhLatheMesh3dTest.cpp)

target_link_libraries(PhLatheMesh3dTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhLatheMesh3dTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhLatheMesh3dTest)

add_executable(PhTimecodeTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTimecodeTest.cpp)

target_link_libraries(PhTimecodeTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhTimecodeTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhTimecodeTest)

add_executable(PhEngineTest ${CMAKE_CURRENT_SOURCE_DIR}/PhEngineTest.cpp)

target_link_libraries(PhEngineTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhEngineTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhEngineTest)

add_executable(PhEngineExportsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhEngineExportsTest.cpp)

target_link_libraries(PhEngineExportsTest PRIVATE PhEngine ${CMAKE_DL_LIBS} GTest::gtest GTest::gtest_main)

set_target_properties(PhEngineExportsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhEngineExportsTest)

add_executable(PhProviderServerTest ${CMAKE_CURRENT_SOURCE_DIR}/PhProviderServerTest.cpp)
target_link_libraries(PhProviderServerTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhProviderServerTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhProviderServerTest)

add_executable(PhVoxelGridTest ${CMAKE_CURRENT_SOURCE_DIR}/PhVoxelGridTest.cpp)
target_link_libraries(PhVoxelGridTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhVoxelGridTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhVoxelGridTest)

add_executable(PhTsdfVolumeTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTsdfVolumeTest.cpp)
target_link_libraries(PhTsdfVolumeTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhTsdfVolumeTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhTsdfVolumeTest)

add_executable(PhCharsetTest ${CMAKE_CURRENT_SOURCE_DIR}/PhCharsetTest.cpp)
target_link_libraries(PhCharsetTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhCharsetTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhCharsetTest)

add_executable(PhInboxesTest ${CMAKE_CURRENT_SOURCE_DIR}/PhInboxesTest.cpp)

target_link_libraries(PhInboxesTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhInboxesTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhInboxesTest)

add_executable(PhDocumentTextTest ${CMAKE_CURRENT_SOURCE_DIR}/PhDocumentTextTest.cpp)
target_link_libraries(PhDocumentTextTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhDocumentTextTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhDocumentTextTest)

add_executable(PhObjectLeasesTest ${CMAKE_CURRENT_SOURCE_DIR}/PhObjectLeasesTest.cpp)

target_link_libraries(PhObjectLeasesTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhObjectLeasesTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhObjectLeasesTest)

add_executable(PhActivityTest ${CMAKE_CURRENT_SOURCE_DIR}/PhActivityTest.cpp)

target_link_libraries(PhActivityTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhActivityTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhActivityTest)

add_executable(PhStepProfileTest ${CMAKE_CURRENT_SOURCE_DIR}/PhStepProfileTest.cpp)

target_link_libraries(PhStepProfileTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhStepProfileTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhStepProfileTest)

add_executable(PhLineEditorTest ${CMAKE_CURRENT_SOURCE_DIR}/PhLineEditorTest.cpp)

target_link_libraries(PhLineEditorTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhLineEditorTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhLineEditorTest)

add_executable(PhLightPictureTest ${CMAKE_CURRENT_SOURCE_DIR}/PhLightPictureTest.cpp)
target_link_libraries(PhLightPictureTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_compile_definitions(PhLightPictureTest PRIVATE
    PH_CORE_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/data")
set_target_properties(PhLightPictureTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhLightPictureTest)

add_executable(PhOutlinesTest ${CMAKE_CURRENT_SOURCE_DIR}/PhOutlinesTest.cpp)
target_link_libraries(PhOutlinesTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhOutlinesTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhOutlinesTest)

add_executable(PhPathEditsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPathEditsTest.cpp)
target_link_libraries(PhPathEditsTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhPathEditsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhPathEditsTest)

add_executable(PhVectorPictureTest ${CMAKE_CURRENT_SOURCE_DIR}/PhVectorPictureTest.cpp)
target_link_libraries(PhVectorPictureTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhVectorPictureTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhVectorPictureTest)

add_executable(PhSvgTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSvgTest.cpp)
target_link_libraries(PhSvgTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhSvgTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhSvgTest)

add_executable(PhClockFollowerTest ${CMAKE_CURRENT_SOURCE_DIR}/PhClockFollowerTest.cpp)

target_link_libraries(PhClockFollowerTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhClockFollowerTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhClockFollowerTest)

add_executable(PhGifTest ${CMAKE_CURRENT_SOURCE_DIR}/PhGifTest.cpp)
target_link_libraries(PhGifTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhGifTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhGifTest)

# libwebp writes what the engine is to read.
add_executable(PhWebpTest ${CMAKE_CURRENT_SOURCE_DIR}/PhWebpTest.cpp)
target_link_libraries(PhWebpTest PRIVATE PhEngine WebP::webp WebP::libwebpmux
    GTest::gtest GTest::gtest_main)
set_target_properties(PhWebpTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhWebpTest)

add_executable(PhViewOccludersTest ${CMAKE_CURRENT_SOURCE_DIR}/PhViewOccludersTest.cpp)

target_link_libraries(PhViewOccludersTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhViewOccludersTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhViewOccludersTest)
add_executable(PhSideBySideTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSideBySideTest.cpp)

target_link_libraries(PhSideBySideTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSideBySideTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSideBySideTest)
add_executable(PhGeometryTest ${CMAKE_CURRENT_SOURCE_DIR}/PhGeometryTest.cpp)

target_link_libraries(PhGeometryTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhGeometryTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhGeometryTest)

add_executable(PhGeometryRebuildTest ${CMAKE_CURRENT_SOURCE_DIR}/PhGeometryRebuildTest.cpp)

target_link_libraries(PhGeometryRebuildTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhGeometryRebuildTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhGeometryRebuildTest)

add_executable(PhGeometryLinesTest ${CMAKE_CURRENT_SOURCE_DIR}/PhGeometryLinesTest.cpp)

target_link_libraries(PhGeometryLinesTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhGeometryLinesTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhGeometryLinesTest)

add_executable(PhReadAheadTest ${CMAKE_CURRENT_SOURCE_DIR}/PhReadAheadTest.cpp)

target_link_libraries(PhReadAheadTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhReadAheadTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhReadAheadTest)
