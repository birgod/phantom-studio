# What needs no browser: addresses, pixels, the shared memory.
add_executable(PhantomBrowserTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomBrowserTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhBrowserAddress.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhBrowserHand.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhBrowserHost.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhBrowserNodes.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhBrowserPage.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhWebBrowserInputComponent3d.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhWebBrowserInputLayerComponent.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhWebBrowserResource.cpp
)
target_include_directories(PhantomBrowserTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src)
target_link_libraries(PhantomBrowserTest PRIVATE
    PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhantomBrowserTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhantomBrowserTest)

# The built bundle, loaded as the engine loads it, showing pages.
add_executable(PhantomBrowserBundleTest PhBrowserBundleTest.cpp)
target_link_libraries(PhantomBrowserBundleTest PRIVATE
    PhEngine GTest::gtest GTest::gtest_main)
target_compile_definitions(PhantomBrowserBundleTest PRIVATE
    PH_BROWSER_BUNDLE="${PH_PLUGIN_DIR}/Browser")
set_target_properties(PhantomBrowserBundleTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
add_dependencies(PhantomBrowserBundleTest PhantomBrowser)
ph_gtest_discover_tests(PhantomBrowserBundleTest PROPERTIES RUN_SERIAL TRUE)
# Pictures come at other moments without a graphics card, which the machine this
# is worked on has.
add_test(NAME PhBrowserBundleTest.NothingIsShownBeforeThePageIsWithoutGpu
    COMMAND PhantomBrowserBundleTest
        --gtest_filter=PhBrowserBundleTest.NothingIsShownBeforeThePageIs
    WORKING_DIRECTORY "$<TARGET_FILE_DIR:PhantomBrowserBundleTest>")
set_tests_properties(PhBrowserBundleTest.NothingIsShownBeforeThePageIsWithoutGpu
    PROPERTIES RUN_SERIAL TRUE ENVIRONMENT "PH_BROWSER_NO_GPU=1")
