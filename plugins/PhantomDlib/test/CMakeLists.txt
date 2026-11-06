add_executable(PhantomDlibTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomDlibTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhDlibFaces.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhDlibCnnDetector.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhDlibRecogniser.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhDlibModelResource.cpp
)

target_include_directories(PhantomDlibTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
)

target_link_libraries(PhantomDlibTest PRIVATE
    PhEngine
    dlib::dlib
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhantomDlibTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module: a
# Windows DLL exports nothing it does not declare, and the plugin declares
# nothing. This keeps the test from passing against a stale module.
add_dependencies(PhantomDlibTest PhantomDlib)

ph_gtest_discover_tests(PhantomDlibTest)

# The built bundle, loaded as the engine loads it. An executable of its own: one
# that compiles the plugin's sources in already has its types.
add_executable(PhantomDlibBundleTest PhDlibBundleTest.cpp)
target_link_libraries(PhantomDlibBundleTest PRIVATE
    PhEngine GTest::gtest GTest::gtest_main)
target_compile_definitions(PhantomDlibBundleTest PRIVATE
    PH_DLIB_BUNDLE="${PH_PLUGIN_DIR}/Dlib")
set_target_properties(PhantomDlibBundleTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
add_dependencies(PhantomDlibBundleTest PhantomDlib)
ph_gtest_discover_tests(PhantomDlibBundleTest PROPERTIES RUN_SERIAL TRUE)
