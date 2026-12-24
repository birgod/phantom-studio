add_executable(PhantomUSDTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomUSDTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhUsdImportTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhUsdMaterialXTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhUsdMotionTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhUsdReadTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhUsdScatterTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhUsdAnimation.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhUsdAssetImporter.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhUsdCodec.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhUsdFrame.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhUsdGeometry.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhUsdLibrary.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhUsdMaterialX.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhUsdMaterials.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhUsdOptics.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhUsdReader.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhUsdScatter.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhUsdShading.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhUsdSkeletons.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhUsdVariants.cpp
)

target_include_directories(PhantomUSDTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomUSDTest PRIVATE
    PhEngine OpenUSD::OpenUSD GTest::gtest GTest::gtest_main)

# The test compiles the plugin's sources rather than linking the module (a
# Windows plugin exports nothing).
add_dependencies(PhantomUSDTest PhantomUSD)

ph_gtest_discover_tests(PhantomUSDTest)

# The built bundle, loaded as the engine loads it. An executable of its own: one
# linked to OpenUSD would find the schemas of the package, not the bundle's.
add_executable(PhantomUSDBundleTest PhUsdBundleTest.cpp)
target_link_libraries(PhantomUSDBundleTest PRIVATE
    PhEngine GTest::gtest GTest::gtest_main)
target_compile_definitions(PhantomUSDBundleTest PRIVATE
    PH_PLUGINS_FOLDER="${PH_PLUGIN_DIR}")
add_dependencies(PhantomUSDBundleTest PhantomUSD)
if(TARGET PhantomOpen3D)
    add_dependencies(PhantomUSDBundleTest PhantomOpen3D)
    target_compile_definitions(PhantomUSDBundleTest PRIVATE PH_HAS_OPEN3D)
endif()
ph_gtest_discover_tests(PhantomUSDBundleTest PROPERTIES RUN_SERIAL TRUE)

set_target_properties(PhantomUSDTest PhantomUSDBundleTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
