add_executable(PhantomOpen3DTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomOpen3DTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhOpen3DProviders.cpp
)

target_include_directories(PhantomOpen3DTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
)

target_link_libraries(PhantomOpen3DTest PRIVATE
    PhEngine Open3D::Open3D GTest::gtest GTest::gtest_main)

set_target_properties(PhantomOpen3DTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module: a
# Windows DLL exports nothing it does not declare, and the plugin declares
# nothing. This keeps the test from passing against a stale module.
add_dependencies(PhantomOpen3DTest PhantomOpen3D)

ph_gtest_discover_tests(PhantomOpen3DTest)

if(UNIX AND NOT APPLE)
    target_link_options(PhantomOpen3DTest PRIVATE -Wl,--as-needed)
endif()
