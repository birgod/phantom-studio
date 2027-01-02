add_executable(PhScene3dTest ${CMAKE_CURRENT_SOURCE_DIR}/PhScene3dTest.cpp)

target_link_libraries(PhScene3dTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhScene3dTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

add_executable(PhGraphSceneTest ${CMAKE_CURRENT_SOURCE_DIR}/PhGraphSceneTest.cpp)

target_link_libraries(PhGraphSceneTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhGraphSceneTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

add_executable(PhLogNodeTest ${CMAKE_CURRENT_SOURCE_DIR}/PhLogNodeTest.cpp)

target_link_libraries(PhLogNodeTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhLogNodeTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

add_executable(PhImageGraphTest ${CMAKE_CURRENT_SOURCE_DIR}/PhImageGraphTest.cpp)

target_link_libraries(PhImageGraphTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhImageGraphTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

add_executable(PhAudioGraphTest ${CMAKE_CURRENT_SOURCE_DIR}/PhAudioGraphTest.cpp)

target_link_libraries(PhAudioGraphTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhAudioGraphTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

add_executable(PhProcessNodeTest ${CMAKE_CURRENT_SOURCE_DIR}/PhProcessNodeTest.cpp)

target_link_libraries(PhProcessNodeTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhProcessNodeTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

add_executable(PhComputerPowerNodeTest ${CMAKE_CURRENT_SOURCE_DIR}/PhComputerPowerNodeTest.cpp)

target_link_libraries(PhComputerPowerNodeTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhComputerPowerNodeTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
add_executable(PhSceneCompositeTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSceneCompositeTest.cpp)

target_link_libraries(PhSceneCompositeTest PRIVATE
    PhEngine
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhSceneCompositeTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

add_executable(PhSwitcherLayerTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSwitcherLayerTest.cpp)

target_link_libraries(PhSwitcherLayerTest PRIVATE
    PhEngine
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhSwitcherLayerTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

add_executable(PhLayoutLayerTest ${CMAKE_CURRENT_SOURCE_DIR}/PhLayoutLayerTest.cpp)

target_link_libraries(PhLayoutLayerTest PRIVATE
    PhEngine
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhLayoutLayerTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

add_executable(PhPanelRowsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPanelRowsTest.cpp)

target_link_libraries(PhPanelRowsTest PRIVATE
    PhEngine
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhPanelRowsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

add_executable(PhWarp2dTest ${CMAKE_CURRENT_SOURCE_DIR}/PhWarp2dTest.cpp)

target_link_libraries(PhWarp2dTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhWarp2dTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

add_executable(PhVectorShape2dTest ${CMAKE_CURRENT_SOURCE_DIR}/PhVectorShape2dTest.cpp)

target_link_libraries(PhVectorShape2dTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhVectorShape2dTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

add_executable(PhSceneRuntimeTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhSceneRuntimeTest.cpp
)

target_link_libraries(PhSceneRuntimeTest PRIVATE
    PhEngine
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhSceneRuntimeTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

add_executable(PhPhysicsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPhysicsTest.cpp)

target_link_libraries(PhPhysicsTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhPhysicsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhScene3dTest)
ph_gtest_discover_tests(PhGraphSceneTest)
ph_gtest_discover_tests(PhLogNodeTest)
ph_gtest_discover_tests(PhImageGraphTest)
ph_gtest_discover_tests(PhAudioGraphTest)
ph_gtest_discover_tests(PhProcessNodeTest)
ph_gtest_discover_tests(PhComputerPowerNodeTest)
ph_gtest_discover_tests(PhSceneCompositeTest)
ph_gtest_discover_tests(PhSwitcherLayerTest)
ph_gtest_discover_tests(PhLayoutLayerTest)
ph_gtest_discover_tests(PhPanelRowsTest)
ph_gtest_discover_tests(PhWarp2dTest)
ph_gtest_discover_tests(PhVectorShape2dTest)

add_executable(PhPathEditLayerTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPathEditLayerTest.cpp)

target_link_libraries(PhPathEditLayerTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhPathEditLayerTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

add_executable(PhGradientEditLayerTest ${CMAKE_CURRENT_SOURCE_DIR}/PhGradientEditLayerTest.cpp)

target_link_libraries(PhGradientEditLayerTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhGradientEditLayerTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

add_executable(PhBoxToolLayerTest ${CMAKE_CURRENT_SOURCE_DIR}/PhBoxToolLayerTest.cpp)

target_link_libraries(PhBoxToolLayerTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhBoxToolLayerTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

add_executable(PhPenLayerTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPenLayerTest.cpp)

target_link_libraries(PhPenLayerTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhPenLayerTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

add_executable(PhShapeLayerTest ${CMAKE_CURRENT_SOURCE_DIR}/PhShapeLayerTest.cpp)

target_link_libraries(PhShapeLayerTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhShapeLayerTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

add_executable(PhShapePartsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhShapePartsTest.cpp)

target_link_libraries(PhShapePartsTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhShapePartsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

add_executable(PhShapeModifiersTest ${CMAKE_CURRENT_SOURCE_DIR}/PhShapeModifiersTest.cpp)

target_link_libraries(PhShapeModifiersTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhShapeModifiersTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

add_executable(PhShapeLayersTest ${CMAKE_CURRENT_SOURCE_DIR}/PhShapeLayersTest.cpp)

target_link_libraries(PhShapeLayersTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhShapeLayersTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

add_executable(PhLottieLayersTest ${CMAKE_CURRENT_SOURCE_DIR}/PhLottieLayersTest.cpp)

target_link_libraries(PhLottieLayersTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhLottieLayersTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

add_executable(PhTextAnimatorTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTextAnimatorTest.cpp)

target_link_libraries(PhTextAnimatorTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhTextAnimatorTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhTextAnimatorTest)

add_executable(PhTextCounterTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTextCounterTest.cpp)

target_link_libraries(PhTextCounterTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhTextCounterTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhTextCounterTest)

add_executable(PhTextAnchorTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTextAnchorTest.cpp)

target_link_libraries(PhTextAnchorTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhTextAnchorTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhTextAnchorTest)

add_executable(PhTextGradientTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTextGradientTest.cpp)

target_link_libraries(PhTextGradientTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhTextGradientTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhTextGradientTest)

add_executable(PhTextOutlineTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTextOutlineTest.cpp)

target_link_libraries(PhTextOutlineTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhTextOutlineTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhTextOutlineTest)

add_executable(PhTextPathTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTextPathTest.cpp)

target_link_libraries(PhTextPathTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhTextPathTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhTextPathTest)
ph_gtest_discover_tests(PhPathEditLayerTest)
ph_gtest_discover_tests(PhGradientEditLayerTest)
ph_gtest_discover_tests(PhBoxToolLayerTest)
ph_gtest_discover_tests(PhPenLayerTest)
ph_gtest_discover_tests(PhShapeLayerTest)
ph_gtest_discover_tests(PhShapeModifiersTest)
ph_gtest_discover_tests(PhShapeLayersTest)
ph_gtest_discover_tests(PhLottieLayersTest)
ph_gtest_discover_tests(PhShapePartsTest)
ph_gtest_discover_tests(PhSceneRuntimeTest)
ph_gtest_discover_tests(PhPhysicsTest)

add_executable(PhDropServerTest ${CMAKE_CURRENT_SOURCE_DIR}/PhDropServerTest.cpp)

target_link_libraries(PhDropServerTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhDropServerTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhDropServerTest)

add_executable(PhObjectPresetTest ${CMAKE_CURRENT_SOURCE_DIR}/PhObjectPresetTest.cpp)

target_link_libraries(PhObjectPresetTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhObjectPresetTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhObjectPresetTest)

add_executable(PhComponentRulesTest ${CMAKE_CURRENT_SOURCE_DIR}/PhComponentRulesTest.cpp)

target_link_libraries(PhComponentRulesTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhComponentRulesTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhComponentRulesTest)

add_executable(PhSignalChainTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSignalChainTest.cpp)
target_link_libraries(PhSignalChainTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhSignalChainTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhSignalChainTest)

add_executable(PhSignalNodesTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSignalNodesTest.cpp)
target_link_libraries(PhSignalNodesTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhSignalNodesTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhSignalNodesTest)

add_executable(PhFolderNodeTest ${CMAKE_CURRENT_SOURCE_DIR}/PhFolderNodeTest.cpp)
target_link_libraries(PhFolderNodeTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhFolderNodeTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhFolderNodeTest)

add_executable(PhSamplerTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSamplerTest.cpp)
target_link_libraries(PhSamplerTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhSamplerTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhSamplerTest)

add_executable(PhMusicNodesTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMusicNodesTest.cpp)
target_link_libraries(PhMusicNodesTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhMusicNodesTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhMusicNodesTest)

add_executable(PhSignalImageTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSignalImageTest.cpp)
target_link_libraries(PhSignalImageTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhSignalImageTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhSignalImageTest)

add_executable(PhVoicesTest ${CMAKE_CURRENT_SOURCE_DIR}/PhVoicesTest.cpp)
target_link_libraries(PhVoicesTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhVoicesTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhVoicesTest)

add_executable(PhAudio3dTest ${CMAKE_CURRENT_SOURCE_DIR}/PhAudio3dTest.cpp)
target_link_libraries(PhAudio3dTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhAudio3dTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhAudio3dTest)

add_executable(PhAudioInputTest ${CMAKE_CURRENT_SOURCE_DIR}/PhAudioInputTest.cpp)
target_link_libraries(PhAudioInputTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhAudioInputTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhAudioInputTest)

add_executable(PhGuideSnapTest ${CMAKE_CURRENT_SOURCE_DIR}/PhGuideSnapTest.cpp)

target_link_libraries(PhGuideSnapTest PRIVATE
    PhEngine
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhGuideSnapTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhGuideSnapTest)

add_executable(PhNodeSizingTest ${CMAKE_CURRENT_SOURCE_DIR}/PhNodeSizingTest.cpp)

target_link_libraries(PhNodeSizingTest PRIVATE
    PhEngine
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhNodeSizingTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhNodeSizingTest)

add_executable(PhLayerSnapLinesTest ${CMAKE_CURRENT_SOURCE_DIR}/PhLayerSnapLinesTest.cpp)

target_link_libraries(PhLayerSnapLinesTest PRIVATE
    PhEngine
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhLayerSnapLinesTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhLayerSnapLinesTest)

add_executable(PhSceneEditsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSceneEditsTest.cpp)

target_link_libraries(PhSceneEditsTest PRIVATE
    PhEngine
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhSceneEditsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSceneEditsTest)

add_executable(PhSceneFlowTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSceneFlowTest.cpp)

target_link_libraries(PhSceneFlowTest PRIVATE
    PhEngine
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhSceneFlowTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSceneFlowTest)

add_executable(PhSceneAssetTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSceneAssetTest.cpp)

target_link_libraries(PhSceneAssetTest PRIVATE
    PhEngine
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhSceneAssetTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSceneAssetTest)

add_executable(PhComponentEditsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhComponentEditsTest.cpp)

target_link_libraries(PhComponentEditsTest PRIVATE
    PhEngine
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhComponentEditsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhComponentEditsTest)

add_executable(PhObjectAffinityTest ${CMAKE_CURRENT_SOURCE_DIR}/PhObjectAffinityTest.cpp)

target_link_libraries(PhObjectAffinityTest PRIVATE
    PhEngine
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhObjectAffinityTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhObjectAffinityTest)

add_executable(PhScene2dTest ${CMAKE_CURRENT_SOURCE_DIR}/PhScene2dTest.cpp)

target_link_libraries(PhScene2dTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhScene2dTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhScene2dTest)

add_executable(PhPointerRoutingTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPointerRoutingTest.cpp)

target_link_libraries(PhPointerRoutingTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhPointerRoutingTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhPointerRoutingTest)

add_executable(PhPointer3dTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPointer3dTest.cpp)

target_link_libraries(PhPointer3dTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhPointer3dTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhPointer3dTest)

add_executable(PhDrawingLayerTest ${CMAKE_CURRENT_SOURCE_DIR}/PhDrawingLayerTest.cpp)

target_link_libraries(PhDrawingLayerTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhDrawingLayerTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhDrawingLayerTest)

add_executable(PhSimulatedImuTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSimulatedImuTest.cpp)

target_link_libraries(PhSimulatedImuTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSimulatedImuTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSimulatedImuTest)

add_executable(PhGraphRunTest ${CMAKE_CURRENT_SOURCE_DIR}/PhGraphRunTest.cpp)

target_link_libraries(PhGraphRunTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhGraphRunTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhGraphRunTest)

add_executable(PhStartedGraphTest ${CMAKE_CURRENT_SOURCE_DIR}/PhStartedGraphTest.cpp)

target_link_libraries(PhStartedGraphTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhStartedGraphTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhStartedGraphTest)

add_executable(PhForEachTest ${CMAKE_CURRENT_SOURCE_DIR}/PhForEachTest.cpp)

target_link_libraries(PhForEachTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhForEachTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhForEachTest)

add_executable(PhGraphComponentTest ${CMAKE_CURRENT_SOURCE_DIR}/PhGraphComponentTest.cpp)

target_link_libraries(PhGraphComponentTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhGraphComponentTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhGraphComponentTest)

add_executable(PhStateMachineTest ${CMAKE_CURRENT_SOURCE_DIR}/PhStateMachineTest.cpp)

target_link_libraries(PhStateMachineTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhStateMachineTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhStateMachineTest)

add_executable(PhRunFromNodeTest ${CMAKE_CURRENT_SOURCE_DIR}/PhRunFromNodeTest.cpp)

target_link_libraries(PhRunFromNodeTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhRunFromNodeTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhRunFromNodeTest)

add_executable(PhExpressionNodeTest ${CMAKE_CURRENT_SOURCE_DIR}/PhExpressionNodeTest.cpp)

target_link_libraries(PhExpressionNodeTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhExpressionNodeTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhExpressionNodeTest)

add_executable(PhPropertyExpressionTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPropertyExpressionTest.cpp)

target_link_libraries(PhPropertyExpressionTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhPropertyExpressionTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhPropertyExpressionTest)

add_executable(PhPropertyLinkTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPropertyLinkTest.cpp)

target_link_libraries(PhPropertyLinkTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhPropertyLinkTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhPropertyLinkTest)

add_executable(PhValueEventNodesTest ${CMAKE_CURRENT_SOURCE_DIR}/PhValueEventNodesTest.cpp)

target_link_libraries(PhValueEventNodesTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhValueEventNodesTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhValueEventNodesTest)

add_executable(PhValueNodesTest ${CMAKE_CURRENT_SOURCE_DIR}/PhValueNodesTest.cpp)

target_link_libraries(PhValueNodesTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhValueNodesTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhValueNodesTest)

add_executable(PhChannelNodesTest ${CMAKE_CURRENT_SOURCE_DIR}/PhChannelNodesTest.cpp)

target_link_libraries(PhChannelNodesTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhChannelNodesTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhChannelNodesTest)

add_executable(PhMotionNodesTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMotionNodesTest.cpp)

target_link_libraries(PhMotionNodesTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhMotionNodesTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhMotionNodesTest)

add_executable(PhMeshCopiesTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMeshCopiesTest.cpp)

target_link_libraries(PhMeshCopiesTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhMeshCopiesTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhMeshCopiesTest)

add_executable(PhSoftBodyTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSoftBodyTest.cpp)

target_link_libraries(PhSoftBodyTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSoftBodyTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSoftBodyTest)

add_executable(PhCopyBodiesTest ${CMAKE_CURRENT_SOURCE_DIR}/PhCopyBodiesTest.cpp)

target_link_libraries(PhCopyBodiesTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhCopyBodiesTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhCopyBodiesTest)

add_executable(PhSwingComponentTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSwingComponentTest.cpp)

target_link_libraries(PhSwingComponentTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSwingComponentTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSwingComponentTest)

add_executable(PhSkinBindTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSkinBindTest.cpp)

target_link_libraries(PhSkinBindTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSkinBindTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSkinBindTest)

add_executable(PhFigureBodiesTest ${CMAKE_CURRENT_SOURCE_DIR}/PhFigureBodiesTest.cpp)

target_link_libraries(PhFigureBodiesTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhFigureBodiesTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhFigureBodiesTest)

add_executable(PhSplineComponentTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSplineComponentTest.cpp)

target_link_libraries(PhSplineComponentTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSplineComponentTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSplineComponentTest)

add_executable(PhSplineShapeComponentsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSplineShapeComponentsTest.cpp)

target_link_libraries(PhSplineShapeComponentsTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSplineShapeComponentsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSplineShapeComponentsTest)

add_executable(PhAudioSpectrumTest ${CMAKE_CURRENT_SOURCE_DIR}/PhAudioSpectrumTest.cpp)

target_link_libraries(PhAudioSpectrumTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhAudioSpectrumTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhAudioSpectrumTest)

add_executable(PhCallMethodNodeTest ${CMAKE_CURRENT_SOURCE_DIR}/PhCallMethodNodeTest.cpp)

target_link_libraries(PhCallMethodNodeTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhCallMethodNodeTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhCallMethodNodeTest)

add_executable(PhVariablesTest ${CMAKE_CURRENT_SOURCE_DIR}/PhVariablesTest.cpp)

target_link_libraries(PhVariablesTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhVariablesTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhVariablesTest)

add_executable(PhVariablesPresetTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhVariablesPresetTest.cpp)

target_link_libraries(PhVariablesPresetTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhVariablesPresetTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhVariablesPresetTest)

add_executable(PhCueListNodeTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhCueListNodeTest.cpp)

target_link_libraries(PhCueListNodeTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhCueListNodeTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhCueListNodeTest)

add_executable(PhControlPanelTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhControlPanelTest.cpp)

target_link_libraries(PhControlPanelTest PRIVATE PhEngine GTest::gtest GTest::gtest_main
    nlohmann_json::nlohmann_json)

set_target_properties(PhControlPanelTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhControlPanelTest)

add_executable(PhSnapshotsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSnapshotsTest.cpp)

target_link_libraries(PhSnapshotsTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSnapshotsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSnapshotsTest)

add_executable(PhDataNodesTest ${CMAKE_CURRENT_SOURCE_DIR}/PhDataNodesTest.cpp)

target_link_libraries(PhDataNodesTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhDataNodesTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhDataNodesTest)

add_executable(PhWirelessTest ${CMAKE_CURRENT_SOURCE_DIR}/PhWirelessTest.cpp)

target_link_libraries(PhWirelessTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhWirelessTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhWirelessTest)

add_executable(PhControlsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhControlsTest.cpp)

target_link_libraries(PhControlsTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhControlsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhControlsTest)

add_executable(PhSoundControlsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSoundControlsTest.cpp)
target_link_libraries(PhSoundControlsTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhSoundControlsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhSoundControlsTest)

add_executable(PhTimelineRecordingTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhTimelineRecordingTest.cpp)

target_link_libraries(PhTimelineRecordingTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhTimelineRecordingTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhTimelineRecordingTest)

add_executable(PhTimelineTrialTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhTimelineTrialTest.cpp)

target_link_libraries(PhTimelineTrialTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhTimelineTrialTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhTimelineTrialTest)

add_executable(PhSpectralTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSpectralTest.cpp)
target_link_libraries(PhSpectralTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhSpectralTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhSpectralTest)

add_executable(PhPitchCorrectionTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPitchCorrectionTest.cpp)
target_link_libraries(PhPitchCorrectionTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhPitchCorrectionTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhPitchCorrectionTest)

add_executable(PhLatencyTest ${CMAKE_CURRENT_SOURCE_DIR}/PhLatencyTest.cpp)
target_link_libraries(PhLatencyTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhLatencyTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhLatencyTest)

add_executable(PhSoundAnalysisTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSoundAnalysisTest.cpp)
target_link_libraries(PhSoundAnalysisTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhSoundAnalysisTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhSoundAnalysisTest)

add_executable(PhMeshModifiersTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMeshModifiersTest.cpp)

target_link_libraries(PhMeshModifiersTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhMeshModifiersTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhMeshModifiersTest)

add_executable(PhGeometryGraphTest ${CMAKE_CURRENT_SOURCE_DIR}/PhGeometryGraphTest.cpp)

target_link_libraries(PhGeometryGraphTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhGeometryGraphTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhGeometryGraphTest)

add_executable(PhTerrainTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTerrainTest.cpp)

target_link_libraries(PhTerrainTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhTerrainTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhTerrainTest)

add_executable(PhTextComponent3dTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTextComponent3dTest.cpp)

target_link_libraries(PhTextComponent3dTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhTextComponent3dTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhTextComponent3dTest)

add_executable(PhOscQueryTest ${CMAKE_CURRENT_SOURCE_DIR}/PhOscQueryTest.cpp)

target_link_libraries(PhOscQueryTest PRIVATE PhEngine GTest::gtest GTest::gtest_main
    nlohmann_json::nlohmann_json)

set_target_properties(PhOscQueryTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhOscQueryTest)

add_executable(PhPerformanceNodeTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPerformanceNodeTest.cpp)

target_link_libraries(PhPerformanceNodeTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhPerformanceNodeTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhPerformanceNodeTest)

add_executable(PhSvgComponent3dTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSvgComponent3dTest.cpp)
target_link_libraries(PhSvgComponent3dTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhSvgComponent3dTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhSvgComponent3dTest)

add_executable(PhShowFlowTest ${CMAKE_CURRENT_SOURCE_DIR}/PhShowFlowTest.cpp)
target_link_libraries(PhShowFlowTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhShowFlowTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhShowFlowTest)

add_executable(PhShowPlayingTest ${CMAKE_CURRENT_SOURCE_DIR}/PhShowPlayingTest.cpp)
target_link_libraries(PhShowPlayingTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhShowPlayingTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhShowPlayingTest)

add_executable(PhCueGridTest ${CMAKE_CURRENT_SOURCE_DIR}/PhCueGridTest.cpp)
target_link_libraries(PhCueGridTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhCueGridTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhCueGridTest)

add_executable(PhPrefabTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPrefabTest.cpp)
target_link_libraries(PhPrefabTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhPrefabTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhPrefabTest)

add_executable(PhTreeChangesTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTreeChangesTest.cpp)
target_link_libraries(PhTreeChangesTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhTreeChangesTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhTreeChangesTest)

add_executable(PhPhysicsReaderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPhysicsReaderTest.cpp)
target_link_libraries(PhPhysicsReaderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhPhysicsReaderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhPhysicsReaderTest)

add_executable(PhTreePassesTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTreePassesTest.cpp)
target_link_libraries(PhTreePassesTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhTreePassesTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhTreePassesTest)

add_executable(PhDrawListTest ${CMAKE_CURRENT_SOURCE_DIR}/PhDrawListTest.cpp)
target_link_libraries(PhDrawListTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhDrawListTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhDrawListTest)

add_executable(PhMovingDetailTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMovingDetailTest.cpp)
target_link_libraries(PhMovingDetailTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhMovingDetailTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhMovingDetailTest)

add_executable(PhNearbyTest ${CMAKE_CURRENT_SOURCE_DIR}/PhNearbyTest.cpp)
target_link_libraries(PhNearbyTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhNearbyTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhNearbyTest)

add_executable(PhVisibleRangeTest ${CMAKE_CURRENT_SOURCE_DIR}/PhVisibleRangeTest.cpp)
target_link_libraries(PhVisibleRangeTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhVisibleRangeTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhVisibleRangeTest)

add_executable(PhModelComponentTest ${CMAKE_CURRENT_SOURCE_DIR}/PhModelComponentTest.cpp)
target_link_libraries(PhModelComponentTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhModelComponentTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhModelComponentTest)

add_executable(PhReplicatorTest ${CMAKE_CURRENT_SOURCE_DIR}/PhReplicatorTest.cpp)
target_link_libraries(PhReplicatorTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhReplicatorTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhReplicatorTest)

add_executable(PhPartLibraryTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPartLibraryTest.cpp)
target_link_libraries(PhPartLibraryTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhPartLibraryTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhPartLibraryTest)

add_executable(PhShowMusicTest ${CMAKE_CURRENT_SOURCE_DIR}/PhShowMusicTest.cpp)
target_link_libraries(PhShowMusicTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhShowMusicTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhShowMusicTest)

add_executable(PhShowVariablesTest ${CMAKE_CURRENT_SOURCE_DIR}/PhShowVariablesTest.cpp)
target_link_libraries(PhShowVariablesTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhShowVariablesTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhShowVariablesTest)

add_executable(PhScenePlayerTest ${CMAKE_CURRENT_SOURCE_DIR}/PhScenePlayerTest.cpp)
target_link_libraries(PhScenePlayerTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhScenePlayerTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhScenePlayerTest)

add_executable(PhSimulationCacheTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSimulationCacheTest.cpp)

target_link_libraries(PhSimulationCacheTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSimulationCacheTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSimulationCacheTest)
