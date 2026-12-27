# The Agent panel's side of the providers there are; no plugin is needed.
find_package(Qt6 REQUIRED COMPONENTS Test)
add_executable(PhAgentModelTest ${CMAKE_CURRENT_SOURCE_DIR}/PhAgentModelTest.cpp)
target_link_libraries(PhAgentModelTest PRIVATE
    PhEditor PhEngine Qt6::Quick Qt6::Test GTest::gtest)
set_target_properties(PhAgentModelTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}")
ph_test_use_offscreen_platform(PhAgentModelTest)
ph_gtest_discover_tests(PhAgentModelTest)
