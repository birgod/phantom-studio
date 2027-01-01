# The tests compile the plugin's sources rather than linking the module (a
# Windows plugin exports nothing), once for all of them.
add_library(PhantomUSDTestSources OBJECT
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhUsdAnimation.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhUsdAssetImporter.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhUsdCodec.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhUsdFrame.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhUsdGeometry.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhUsdLibrary.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhUsdMaterialWriter.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhUsdMaterialX.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhUsdMaterialXWriter.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhUsdMaterials.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhUsdMotion.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhUsdNames.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhUsdOptics.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhUsdPackage.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhUsdPhysics.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhUsdPhysicsWriter.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhUsdReader.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhUsdScatter.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhUsdSceneExporter.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhUsdShading.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhUsdSkeletons.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhUsdStageWriter.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhUsdVariants.cpp
)
target_include_directories(PhantomUSDTestSources PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/../src)
target_link_libraries(PhantomUSDTestSources PUBLIC PhEngine OpenUSD::OpenUSD)

# OpenUSD looks for its schemas beside its library. On Windows that is a copy
# beside the tests, which the schemas do not come with, so they are told where
# the package has them.
set(PH_USD_TEST_PROPERTIES "")
if(WIN32)
    set(PH_USD_TEST_PROPERTIES PROPERTIES
        ENVIRONMENT "PHANTOM_USD_PLUGINPATH=${openusd_RES_DIRS_RELEASE}")
endif()

add_executable(PhantomUSDTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomUSDTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhUsdExportTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhUsdImportTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhUsdMaterialXTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhUsdMotionTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhUsdMovingTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhUsdPhysicsTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhUsdReadTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhUsdScatterTest.cpp
)
target_link_libraries(PhantomUSDTest PRIVATE
    PhantomUSDTestSources GTest::gtest GTest::gtest_main)
add_dependencies(PhantomUSDTest PhantomUSD)

ph_gtest_discover_tests(PhantomUSDTest ${PH_USD_TEST_PROPERTIES})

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

# What a file says of bodies and joints, played by each physics backend that is
# built.
function(ph_usd_simulation_test PLUGIN PROVIDER)
    if(NOT TARGET ${PLUGIN})
        return()
    endif()
    set(NAME ${PLUGIN}USDTest)
    # The backend's sources too, with what its module links: a plugin module on
    # Windows exports nothing to link against. Linking the module itself still
    # brings its usage requirements (Jolt's defines and flags).
    file(GLOB _ph_backend_sources CONFIGURE_DEPENDS
         ${CMAKE_SOURCE_DIR}/plugins/${PLUGIN}/src/*.cpp)
    add_executable(${NAME} PhUsdSimulationTest.cpp ${_ph_backend_sources})
    target_compile_definitions(${NAME} PRIVATE
        PH_USD_PROVIDER=${PROVIDER}
        PH_USD_PROVIDER_HEADER="${PROVIDER}.hpp")
    target_include_directories(${NAME} PRIVATE
        ${CMAKE_SOURCE_DIR}/plugins/${PLUGIN}/src)
    target_link_libraries(${NAME} PRIVATE
        PhantomUSDTestSources
        ${PLUGIN} $<TARGET_PROPERTY:${PLUGIN},LINK_LIBRARIES>
        GTest::gtest GTest::gtest_main)
    # With the backend's linker too: lld refuses libmujoco, so MuJoCo's module
    # links with the GNU one.
    get_target_property(_ph_backend_linker ${PLUGIN} LINKER_TYPE)
    if(_ph_backend_linker)
        set_target_properties(${NAME} PROPERTIES LINKER_TYPE ${_ph_backend_linker})
    endif()
    # A backend's flags (Jolt's alignment define) may not match the shared
    # precompiled header.
    set_target_properties(${NAME} PROPERTIES
        PH_NO_SHARED_PCH ON
        LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
        RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
        PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    )
    add_dependencies(${NAME} PhantomUSD)
    ph_gtest_discover_tests(${NAME} ${PH_USD_TEST_PROPERTIES})
endfunction()

ph_usd_simulation_test(PhantomJolt PhJoltProvider)
ph_usd_simulation_test(PhantomBullet PhBulletProvider)
ph_usd_simulation_test(PhantomMujoco PhMujocoProvider)
