# The About window's page: what it makes, and the licences it shows.
find_package(Qt6 REQUIRED COMPONENTS Test)
add_executable(PhAboutDialogTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhAboutDialogTest.cpp)
target_link_libraries(PhAboutDialogTest PRIVATE
    PhEditor Qt6::Quick Qt6::Test GTest::gtest)
set_target_properties(PhAboutDialogTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}")
ph_test_use_offscreen_platform(PhAboutDialogTest)
ph_gtest_discover_tests(PhAboutDialogTest)
