add_executable(PhSharedFrameSurfaceTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhSharedFrameSurfaceTest.cpp)

# Against PhEditor itself: the textures a view shares with the engine are made
# by the editor's own code, on the device Qt Quick draws with.
target_link_libraries(PhSharedFrameSurfaceTest PRIVATE
    PhEditor PhEngine Qt6::Quick GTest::gtest)

set_target_properties(PhSharedFrameSurfaceTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSharedFrameSurfaceTest)

add_executable(PhSceneCompositeViewTest PhSceneCompositeViewTest.cpp)
target_link_libraries(PhSceneCompositeViewTest PRIVATE
    PhEditor PhEngine Qt6::Quick GTest::gtest)
set_target_properties(PhSceneCompositeViewTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}")
ph_test_use_offscreen_platform(PhSceneCompositeViewTest)
ph_gtest_discover_tests(PhSceneCompositeViewTest)

add_executable(PhSceneViewScaleTest PhSceneViewScaleTest.cpp)
target_link_libraries(PhSceneViewScaleTest PRIVATE
    PhEditor PhEngine Qt6::Quick GTest::gtest)
set_target_properties(PhSceneViewScaleTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}")
ph_test_use_offscreen_platform(PhSceneViewScaleTest)
ph_gtest_discover_tests(PhSceneViewScaleTest)

add_executable(PhScene3dViewTest PhScene3dViewTest.cpp)
target_link_libraries(PhScene3dViewTest PRIVATE
    PhEditor PhEngine Qt6::Quick GTest::gtest)
set_target_properties(PhScene3dViewTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}")
ph_test_use_offscreen_platform(PhScene3dViewTest)
ph_gtest_discover_tests(PhScene3dViewTest)
