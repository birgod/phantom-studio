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
