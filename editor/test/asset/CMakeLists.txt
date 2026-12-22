find_package(Qt6 REQUIRED COMPONENTS Test)
add_executable(PhAssetLabelsTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhAssetLabelsTest.cpp)

# Against PhEditor itself: the labels are the browser's own, and what they are
# derived from is the engine's type registry.
target_link_libraries(PhAssetLabelsTest PRIVATE
    PhEditor PhEngine Qt6::Core Qt6::Test GTest::gtest GTest::gtest_main)

set_target_properties(PhAssetLabelsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhAssetLabelsTest)
