add_executable(PhantomOnlineAssetsTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomOnlineAssetsTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhAmbientCg.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhBlendKit.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhOnlineAssetsSettings.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPolyHaven.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhSiteApi.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhSketchfab.cpp
)

target_include_directories(PhantomOnlineAssetsTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomOnlineAssetsTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhantomOnlineAssetsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module (a
# Windows plugin exports nothing).
add_dependencies(PhantomOnlineAssetsTest PhantomOnlineAssets)

ph_gtest_discover_tests(PhantomOnlineAssetsTest)
