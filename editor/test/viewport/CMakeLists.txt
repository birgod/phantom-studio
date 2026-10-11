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

add_executable(PhScene2dViewTest PhScene2dViewTest.cpp)
target_link_libraries(PhScene2dViewTest PRIVATE
    PhEditor PhEngine Qt6::Quick GTest::gtest)
set_target_properties(PhScene2dViewTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}")
ph_test_use_offscreen_platform(PhScene2dViewTest)
ph_gtest_discover_tests(PhScene2dViewTest)
