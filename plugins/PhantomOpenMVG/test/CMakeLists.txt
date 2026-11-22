add_executable(PhantomOpenMVGTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomOpenMVGTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhOpenMvgSfm.cpp
)

target_include_directories(PhantomOpenMVGTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
)

target_link_libraries(PhantomOpenMVGTest PRIVATE
    PhEngine OpenMVG::openMVG_sfm OpenMVG::openMVG_matching_image_collection
    OpenMVG::openMVG_features OpenMVG::openMVG_exif GTest::gtest GTest::gtest_main)

set_target_properties(PhantomOpenMVGTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module: a
# Windows DLL exports nothing it does not declare, and the plugin declares
# nothing. This keeps the test from passing against a stale module.
add_dependencies(PhantomOpenMVGTest PhantomOpenMVG)

ph_gtest_discover_tests(PhantomOpenMVGTest)
