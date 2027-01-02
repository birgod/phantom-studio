add_executable(PhGraphHolesTest ${CMAKE_CURRENT_SOURCE_DIR}/PhGraphHolesTest.cpp)

target_link_libraries(PhGraphHolesTest PRIVATE
    PhEditor PhEngine Qt6::Core GTest::gtest GTest::gtest_main)

target_include_directories(PhGraphHolesTest PRIVATE
    ${CMAKE_SOURCE_DIR}/engine/test/scene)

set_target_properties(PhGraphHolesTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhGraphHolesTest)

add_executable(PhShaderGraphEditTest ${CMAKE_CURRENT_SOURCE_DIR}/PhShaderGraphEditTest.cpp)

target_link_libraries(PhShaderGraphEditTest PRIVATE
    PhEditor PhEngine Qt6::Core Qt6::Gui GTest::gtest)

set_target_properties(PhShaderGraphEditTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhShaderGraphEditTest)

add_executable(PhExpressionNodeEditTest ${CMAKE_CURRENT_SOURCE_DIR}/PhExpressionNodeEditTest.cpp)

target_link_libraries(PhExpressionNodeEditTest PRIVATE
    PhEditor PhEngine Qt6::Core Qt6::Gui GTest::gtest)

set_target_properties(PhExpressionNodeEditTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhExpressionNodeEditTest)

# The canvas itself, used with the mouse.
find_package(Qt6 REQUIRED COMPONENTS Test)
add_executable(PhGraphWirePointsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhGraphWirePointsTest.cpp)

target_link_libraries(PhGraphWirePointsTest PRIVATE
    PhEditor PhEngine Qt6::Quick Qt6::Test GTest::gtest)

set_target_properties(PhGraphWirePointsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_test_use_offscreen_platform(PhGraphWirePointsTest)
ph_gtest_discover_tests(PhGraphWirePointsTest)

add_executable(PhSceneFlowEditTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSceneFlowEditTest.cpp)

target_link_libraries(PhSceneFlowEditTest PRIVATE
    PhEditor PhEngine Qt6::Quick Qt6::Test GTest::gtest)

set_target_properties(PhSceneFlowEditTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_test_use_offscreen_platform(PhSceneFlowEditTest)
ph_gtest_discover_tests(PhSceneFlowEditTest)
