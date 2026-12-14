add_executable(PhWorkbenchStackTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhWorkbenchStackTest.cpp)

target_link_libraries(PhWorkbenchStackTest PRIVATE
    PhEditor Qt6::Widgets GTest::gtest)

set_target_properties(PhWorkbenchStackTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_test_use_offscreen_platform(PhWorkbenchStackTest)

ph_gtest_discover_tests(PhWorkbenchStackTest)
