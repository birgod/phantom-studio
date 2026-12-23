# What the dialog offers of real scenes, drawn offscreen.
find_package(Qt6 REQUIRED COMPONENTS Test)
add_executable(PhMovieRenderModelTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMovieRenderModelTest.cpp)
target_link_libraries(PhMovieRenderModelTest PRIVATE
    PhEditor PhEngine Qt6::Quick Qt6::Test GTest::gtest)
set_target_properties(PhMovieRenderModelTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}")
ph_test_use_offscreen_platform(PhMovieRenderModelTest)
ph_gtest_discover_tests(PhMovieRenderModelTest)
