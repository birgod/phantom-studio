add_executable(PhantomBox2DTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomBox2DTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhBox2dWorld.cpp
)

target_include_directories(PhantomBox2DTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomBox2DTest PRIVATE PhEngine box2d::box2d GTest::gtest GTest::gtest_main)

set_target_properties(PhantomBox2DTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module (a
# Windows plugin exports nothing).
add_dependencies(PhantomBox2DTest PhantomBox2D)

ph_gtest_discover_tests(PhantomBox2DTest)
