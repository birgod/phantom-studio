# A render test holds a GPU device of its own. RESOURCE_LOCK gpu runs them
# one at a time, as RUN_SERIAL did, but beside the tests that need no GPU:
# alone, the 400 of them left three of a CI runner's four cores idle for over
# three minutes. ⚠️ The COST puts them first: ctest starts tests in order of
# cost, then of number, and theirs come late; reached after the rest had
# finished, they ran one at a time with nothing beside them all the same.
# RUN_SERIAL is kept where a test needs the machine to itself:
# PhProjectorRenderTest (it tears its device down and brings it back up),
# PhFillKeyRenderTest (it counts frames against the clock) and the render tests
# that keep real time (tools/ci/realtime-tests.txt).
#
# ⚠️ CI on Windows and macOS runs all cases of such a program in one process
# (PH_GPU_TESTS_BY_PROGRAM), so a case must not count on being the first: what
# the whole process shares has what the ones before it left there.
set(PH_GPU_TEST RESOURCE_LOCK gpu COST 1000)

add_executable(PhWindowOutputTest ${CMAKE_CURRENT_SOURCE_DIR}/PhWindowOutputTest.cpp)

target_link_libraries(PhWindowOutputTest PRIVATE
    PhEngine
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhWindowOutputTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhWindowOutputTest)

add_executable(PhLightingRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhLightingRenderTest.cpp)

target_link_libraries(PhLightingRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhLightingRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhLightingRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhPbrLobesRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPbrLobesRenderTest.cpp)

target_link_libraries(PhPbrLobesRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhPbrLobesRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhPbrLobesRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhDecalRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhDecalRenderTest.cpp)

target_link_libraries(PhDecalRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhDecalRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhDecalRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhAreaLightRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhAreaLightRenderTest.cpp)

target_link_libraries(PhAreaLightRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhAreaLightRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhAreaLightRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhLightGizmoRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhLightGizmoRenderTest.cpp)

target_link_libraries(PhLightGizmoRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhLightGizmoRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhLightGizmoRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhProjectorLightRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhProjectorLightRenderTest.cpp)

target_link_libraries(PhProjectorLightRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhProjectorLightRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhProjectorLightRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhPanoramicCameraRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPanoramicCameraRenderTest.cpp)

target_link_libraries(PhPanoramicCameraRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhPanoramicCameraRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhPanoramicCameraRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhReflectionProbeRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhReflectionProbeRenderTest.cpp)

target_link_libraries(PhReflectionProbeRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhReflectionProbeRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhReflectionProbeRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhPanoramicProjectorRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPanoramicProjectorRenderTest.cpp)

target_link_libraries(PhPanoramicProjectorRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhPanoramicProjectorRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhPanoramicProjectorRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhLayerMaskRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhLayerMaskRenderTest.cpp)

target_link_libraries(PhLayerMaskRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhLayerMaskRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhLayerMaskRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhVisibleRangeRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhVisibleRangeRenderTest.cpp)

target_link_libraries(PhVisibleRangeRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhVisibleRangeRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhVisibleRangeRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhMeshVerticesRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMeshVerticesRenderTest.cpp)

target_link_libraries(PhMeshVerticesRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhMeshVerticesRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhMeshVerticesRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhManyLightsRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhManyLightsRenderTest.cpp)

target_link_libraries(PhManyLightsRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhManyLightsRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhManyLightsRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhShadowRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhShadowRenderTest.cpp)

target_link_libraries(PhShadowRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhShadowRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhShadowRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhMeshDetailTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMeshDetailTest.cpp)

target_link_libraries(PhMeshDetailTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhMeshDetailTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhMeshDetailTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhPictureCompressorTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPictureCompressorTest.cpp)

target_link_libraries(PhPictureCompressorTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhPictureCompressorTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhPictureCompressorTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhPictureMipmapsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPictureMipmapsTest.cpp)

target_link_libraries(PhPictureMipmapsTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhPictureMipmapsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhPictureMipmapsTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhShadingModeRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhShadingModeRenderTest.cpp)

target_link_libraries(PhShadingModeRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhShadingModeRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhShadingModeRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhEnvironmentRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhEnvironmentRenderTest.cpp)

target_link_libraries(PhEnvironmentRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhEnvironmentRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhEnvironmentRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhPostProcessRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPostProcessRenderTest.cpp)

target_link_libraries(PhPostProcessRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhPostProcessRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhPostProcessRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhAmbientOcclusionRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhAmbientOcclusionRenderTest.cpp)

target_link_libraries(PhAmbientOcclusionRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhAmbientOcclusionRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhAmbientOcclusionRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhPostEffectsRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPostEffectsRenderTest.cpp)

target_link_libraries(PhPostEffectsRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhPostEffectsRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhPostEffectsRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhMeshCopiesRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMeshCopiesRenderTest.cpp)

target_link_libraries(PhMeshCopiesRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhMeshCopiesRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhMeshCopiesRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhCopyPosesTest ${CMAKE_CURRENT_SOURCE_DIR}/PhCopyPosesTest.cpp)

target_link_libraries(PhCopyPosesTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhCopyPosesTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhCopyPosesTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhCrowdTest ${CMAKE_CURRENT_SOURCE_DIR}/PhCrowdTest.cpp)

target_link_libraries(PhCrowdTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhCrowdTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhCrowdTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhGpuPointsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhGpuPointsTest.cpp)

target_link_libraries(PhGpuPointsTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhGpuPointsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhGpuPointsTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhNearPointsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhNearPointsTest.cpp)

target_link_libraries(PhNearPointsTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhNearPointsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhNearPointsTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhParticleMeshRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhParticleMeshRenderTest.cpp)

target_link_libraries(PhParticleMeshRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhParticleMeshRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhParticleMeshRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhParticleCollisionTest ${CMAKE_CURRENT_SOURCE_DIR}/PhParticleCollisionTest.cpp)

target_link_libraries(PhParticleCollisionTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhParticleCollisionTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhParticleCollisionTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhParticleForceTest ${CMAKE_CURRENT_SOURCE_DIR}/PhParticleForceTest.cpp)

target_link_libraries(PhParticleForceTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhParticleForceTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhParticleForceTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhParticleReturnTest ${CMAKE_CURRENT_SOURCE_DIR}/PhParticleReturnTest.cpp)

target_link_libraries(PhParticleReturnTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhParticleReturnTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhParticleReturnTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhParticleLiquidTest ${CMAKE_CURRENT_SOURCE_DIR}/PhParticleLiquidTest.cpp)

target_link_libraries(PhParticleLiquidTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhParticleLiquidTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhParticleLiquidTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhParticleMatterTest ${CMAKE_CURRENT_SOURCE_DIR}/PhParticleMatterTest.cpp)

target_link_libraries(PhParticleMatterTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhParticleMatterTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhParticleMatterTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhLiquidSurfaceTest ${CMAKE_CURRENT_SOURCE_DIR}/PhLiquidSurfaceTest.cpp)

target_link_libraries(PhLiquidSurfaceTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhLiquidSurfaceTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhLiquidSurfaceTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhParticleEventsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhParticleEventsTest.cpp)

target_link_libraries(PhParticleEventsTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhParticleEventsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhParticleEventsTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhParticleSplashTest ${CMAKE_CURRENT_SOURCE_DIR}/PhParticleSplashTest.cpp)

target_link_libraries(PhParticleSplashTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhParticleSplashTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhParticleSplashTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhDistanceFieldTest ${CMAKE_CURRENT_SOURCE_DIR}/PhDistanceFieldTest.cpp)

target_link_libraries(PhDistanceFieldTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhDistanceFieldTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhDistanceFieldTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhHeightFieldTest ${CMAKE_CURRENT_SOURCE_DIR}/PhHeightFieldTest.cpp)

target_link_libraries(PhHeightFieldTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhHeightFieldTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhHeightFieldTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhParticleAirTest ${CMAKE_CURRENT_SOURCE_DIR}/PhParticleAirTest.cpp)

target_link_libraries(PhParticleAirTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhParticleAirTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhParticleAirTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhParticleRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhParticleRenderTest.cpp)

target_link_libraries(PhParticleRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhParticleRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhParticleRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhGpuSortTest ${CMAKE_CURRENT_SOURCE_DIR}/PhGpuSortTest.cpp)

target_link_libraries(PhGpuSortTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhGpuSortTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhGpuSortTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhSceneViewRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSceneViewRenderTest.cpp)

target_link_libraries(PhSceneViewRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSceneViewRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhSceneViewRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhSurfaceMaterialRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSurfaceMaterialRenderTest.cpp)

target_link_libraries(PhSurfaceMaterialRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSurfaceMaterialRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhSurfaceMaterialRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhProjectorRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhProjectorRenderTest.cpp)

target_link_libraries(PhProjectorRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhProjectorRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# SurvivesEngineRestart tears the GPU device down and brings it back up; run it
# alone, since doing that while the rest of the suite holds its own devices
# trips the driver rather than anything under test.
ph_gtest_discover_tests(PhProjectorRenderTest PROPERTIES RUN_SERIAL TRUE)

add_executable(PhLightMapBakerTest ${CMAKE_CURRENT_SOURCE_DIR}/PhLightMapBakerTest.cpp)

target_link_libraries(PhLightMapBakerTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhLightMapBakerTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhLightMapBakerTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhNamedCameraRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhNamedCameraRenderTest.cpp)

target_link_libraries(PhNamedCameraRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhNamedCameraRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhNamedCameraRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhLensWarpRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhLensWarpRenderTest.cpp)

target_link_libraries(PhLensWarpRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhLensWarpRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhLensWarpRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhStereoCameraRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhStereoCameraRenderTest.cpp)

target_link_libraries(PhStereoCameraRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhStereoCameraRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhStereoCameraRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhStereoPanoramaRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhStereoPanoramaRenderTest.cpp)

target_link_libraries(PhStereoPanoramaRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhStereoPanoramaRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhStereoPanoramaRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhUvCameraRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhUvCameraRenderTest.cpp)

target_link_libraries(PhUvCameraRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhUvCameraRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhUvCameraRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhBlockTextureRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhBlockTextureRenderTest.cpp)

target_link_libraries(PhBlockTextureRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhBlockTextureRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhBlockTextureRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhOutputCompositorTest ${CMAKE_CURRENT_SOURCE_DIR}/PhOutputCompositorTest.cpp)

target_link_libraries(PhOutputCompositorTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhOutputCompositorTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhOutputCompositorTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhReadbackOutputTargetTest ${CMAKE_CURRENT_SOURCE_DIR}/PhReadbackOutputTargetTest.cpp)

target_link_libraries(PhReadbackOutputTargetTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhReadbackOutputTargetTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhReadbackOutputTargetTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhGpuTextureUploadTest ${CMAKE_CURRENT_SOURCE_DIR}/PhGpuTextureUploadTest.cpp)

target_link_libraries(PhGpuTextureUploadTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhGpuTextureUploadTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhGpuTextureUploadTest PROPERTIES ${PH_GPU_TEST})

# Shaders of the tests alone, beside the engine's and not among them.
ph_compile_shaders(PhGpuTestShaders
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/shader
    OUTPUT_DIR ${PH_BIN_DIR}/test_shader
)

add_executable(PhGpuStorageTextureTest ${CMAKE_CURRENT_SOURCE_DIR}/PhGpuStorageTextureTest.cpp)
add_dependencies(PhGpuStorageTextureTest PhGpuTestShaders)

target_link_libraries(PhGpuStorageTextureTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhGpuStorageTextureTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhGpuStorageTextureTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhVolumeSolverTest ${CMAKE_CURRENT_SOURCE_DIR}/PhVolumeSolverTest.cpp)

target_link_libraries(PhVolumeSolverTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhVolumeSolverTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhVolumeSolverTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhFurTest ${CMAKE_CURRENT_SOURCE_DIR}/PhFurTest.cpp)

target_link_libraries(PhFurTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhFurTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhFurTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhSceneShots3dTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSceneShots3dTest.cpp)

target_link_libraries(PhSceneShots3dTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSceneShots3dTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhSceneShots3dTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhWaterSurfaceTest ${CMAKE_CURRENT_SOURCE_DIR}/PhWaterSurfaceTest.cpp)

target_link_libraries(PhWaterSurfaceTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhWaterSurfaceTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhWaterSurfaceTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhVolumeFieldTest ${CMAKE_CURRENT_SOURCE_DIR}/PhVolumeFieldTest.cpp)

target_link_libraries(PhVolumeFieldTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhVolumeFieldTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhVolumeFieldTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhVolumeMeshTest ${CMAKE_CURRENT_SOURCE_DIR}/PhVolumeMeshTest.cpp)

target_link_libraries(PhVolumeMeshTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhVolumeMeshTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhVolumeMeshTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhVolumeRendererTest ${CMAKE_CURRENT_SOURCE_DIR}/PhVolumeRendererTest.cpp)

target_link_libraries(PhVolumeRendererTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhVolumeRendererTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhVolumeRendererTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhGpuFenceTest ${CMAKE_CURRENT_SOURCE_DIR}/PhGpuFenceTest.cpp)

target_link_libraries(PhGpuFenceTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhGpuFenceTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhGpuFenceTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhGpuMemoryMoveTest ${CMAKE_CURRENT_SOURCE_DIR}/PhGpuMemoryMoveTest.cpp)

target_link_libraries(PhGpuMemoryMoveTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhGpuMemoryMoveTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhGpuMemoryMoveTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhGpuMemoryTest ${CMAKE_CURRENT_SOURCE_DIR}/PhGpuMemoryTest.cpp)

target_link_libraries(PhGpuMemoryTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhGpuMemoryTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhGpuMemoryTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhGpuMeterTest ${CMAKE_CURRENT_SOURCE_DIR}/PhGpuMeterTest.cpp)

target_link_libraries(PhGpuMeterTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhGpuMeterTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhGpuMeterTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhGpuSharedTextureTest ${CMAKE_CURRENT_SOURCE_DIR}/PhGpuSharedTextureTest.cpp)

target_link_libraries(PhGpuSharedTextureTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
# The other side of a shared texture is played by the graphics API itself:
# Direct3D 12 on Windows, Metal on macOS, Vulkan elsewhere when its headers
# and loader are around. Without any, only the protocol is tested.
if(WIN32)
    target_link_libraries(PhGpuSharedTextureTest PRIVATE d3d12 dxgi)
elseif(APPLE)
    # Metal is spoken in Objective-C: the test is compiled as Objective-C++.
    set_source_files_properties(
        ${CMAKE_CURRENT_SOURCE_DIR}/PhGpuSharedTextureTest.cpp
        PROPERTIES COMPILE_OPTIONS "-xobjective-c++;-fobjc-arc")
    target_link_libraries(PhGpuSharedTextureTest PRIVATE
        "-framework Metal"
        "-framework CoreVideo"
        "-framework Foundation"
    )
    target_compile_definitions(PhGpuSharedTextureTest PRIVATE PH_TEST_METAL)
else()
    find_package(Vulkan QUIET)
    if(Vulkan_FOUND)
        target_link_libraries(PhGpuSharedTextureTest PRIVATE Vulkan::Vulkan)
        target_compile_definitions(PhGpuSharedTextureTest PRIVATE PH_TEST_VULKAN)
    endif()
endif()

set_target_properties(PhGpuSharedTextureTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhGpuSharedTextureTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhYuvTextureRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhYuvTextureRenderTest.cpp)

target_link_libraries(PhYuvTextureRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhYuvTextureRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhYuvTextureRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhQuadOrientationRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhQuadOrientationRenderTest.cpp)

target_link_libraries(PhQuadOrientationRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhQuadOrientationRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhQuadOrientationRenderTest PROPERTIES ${PH_GPU_TEST})


add_executable(PhLayerBlendRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhLayerBlendRenderTest.cpp)

target_link_libraries(PhLayerBlendRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhLayerBlendRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhLayerBlendRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhLayerCropRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhLayerCropRenderTest.cpp)

target_link_libraries(PhLayerCropRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhLayerCropRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhLayerCropRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhStructuredLightRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhStructuredLightRenderTest.cpp)

target_link_libraries(PhStructuredLightRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhStructuredLightRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhStructuredLightRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhProceduralLayerRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhProceduralLayerRenderTest.cpp)

target_link_libraries(PhProceduralLayerRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhProceduralLayerRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhProceduralLayerRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhPanelRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPanelRenderTest.cpp)

target_link_libraries(PhPanelRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhPanelRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhPanelRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhSwitcherRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSwitcherRenderTest.cpp)

target_link_libraries(PhSwitcherRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSwitcherRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSwitcherRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhCanvasSourceRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhCanvasSourceRenderTest.cpp)

target_link_libraries(PhCanvasSourceRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhCanvasSourceRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhCanvasSourceRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhProgramRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhProgramRenderTest.cpp)

target_link_libraries(PhProgramRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhProgramRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhProgramRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhCanvasTargetRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhCanvasTargetRenderTest.cpp)

target_link_libraries(PhCanvasTargetRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhCanvasTargetRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhCanvasTargetRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhHdrCanvasRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhHdrCanvasRenderTest.cpp)

target_link_libraries(PhHdrCanvasRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhHdrCanvasRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhHdrCanvasRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhVideoWallPipelineRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhVideoWallPipelineRenderTest.cpp)

target_link_libraries(PhVideoWallPipelineRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhVideoWallPipelineRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhVideoWallPipelineRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhCameraSourceRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhCameraSourceRenderTest.cpp)

target_link_libraries(PhCameraSourceRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhCameraSourceRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhCameraSourceRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhSceneDependencyRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSceneDependencyRenderTest.cpp)

target_link_libraries(PhSceneDependencyRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSceneDependencyRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Keeps real time (tools/ci/realtime-tests.txt): alone, not beside the rest.
ph_gtest_discover_tests(PhSceneDependencyRenderTest PROPERTIES RUN_SERIAL TRUE)

add_executable(PhGuideOverlayRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhGuideOverlayRenderTest.cpp)

target_link_libraries(PhGuideOverlayRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhGuideOverlayRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhGuideOverlayRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhGridStabilityRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhGridStabilityRenderTest.cpp)

target_link_libraries(PhGridStabilityRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhGridStabilityRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhGridStabilityRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhMeshPreviewRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMeshPreviewRenderTest.cpp)

target_link_libraries(PhMeshPreviewRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhMeshPreviewRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhMeshPreviewRenderTest)

add_executable(PhPartPictureTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPartPictureTest.cpp)

target_link_libraries(PhPartPictureTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhPartPictureTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhPartPictureTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhLineMeshRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhLineMeshRenderTest.cpp)

target_link_libraries(PhLineMeshRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhLineMeshRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhLineMeshRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhSceneCaptureRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSceneCaptureRenderTest.cpp)

target_link_libraries(PhSceneCaptureRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSceneCaptureRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSceneCaptureRenderTest)

add_executable(PhLayerColorAdjustRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhLayerColorAdjustRenderTest.cpp)

target_link_libraries(PhLayerColorAdjustRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhLayerColorAdjustRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhLayerColorAdjustRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhSensorRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSensorRenderTest.cpp)

target_link_libraries(PhSensorRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSensorRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhSensorRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhSkinnedMeshRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSkinnedMeshRenderTest.cpp)

target_link_libraries(PhSkinnedMeshRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSkinnedMeshRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhSkinnedMeshRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhPlateMatchRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPlateMatchRenderTest.cpp)

target_link_libraries(PhPlateMatchRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhPlateMatchRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Keeps real time (tools/ci/realtime-tests.txt): alone, not beside the rest.
ph_gtest_discover_tests(PhPlateMatchRenderTest PROPERTIES RUN_SERIAL TRUE)

add_executable(PhHoldoutRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhHoldoutRenderTest.cpp)

target_link_libraries(PhHoldoutRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhHoldoutRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhHoldoutRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhFillKeyRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhFillKeyRenderTest.cpp)

target_link_libraries(PhFillKeyRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhFillKeyRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# FillAndKeyAreOfOneFrame pairs the two cables' frames by when they began,
# 12 ms apart at most, and wants over 40 pairs in 2.5 s. Beside the rest on a
# CI runner's WARP it got 9 pairs, or 2 split ones. Alone it passes, so it runs
# alone.
ph_gtest_discover_tests(PhFillKeyRenderTest PROPERTIES RUN_SERIAL TRUE)

add_executable(PhProjectorLensRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhProjectorLensRenderTest.cpp)

target_link_libraries(PhProjectorLensRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhProjectorLensRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhProjectorLensRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhShapeRenderer2dRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhShapeRenderer2dRenderTest.cpp)

target_link_libraries(PhShapeRenderer2dRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhShapeRenderer2dRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhShapeRenderer2dRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhVectorRenderer2dRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhVectorRenderer2dRenderTest.cpp)

target_link_libraries(PhVectorRenderer2dRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhVectorRenderer2dRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhVectorRenderer2dRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhLottieRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhLottieRenderTest.cpp)

# libwebp writes a picture ThorVG does not read.
target_link_libraries(PhLottieRenderTest PRIVATE PhEngine WebP::webp GTest::gtest GTest::gtest_main)

set_target_properties(PhLottieRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhLottieRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhScene2dRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhScene2dRenderTest.cpp)

target_link_libraries(PhScene2dRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhScene2dRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhScene2dRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhObjectDetectorRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhObjectDetectorRenderTest.cpp)

target_link_libraries(PhObjectDetectorRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhObjectDetectorRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhObjectDetectorRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhPointCloudRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPointCloudRenderTest.cpp)

target_link_libraries(PhPointCloudRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhPointCloudRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhPointCloudRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhFogRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhFogRenderTest.cpp)

target_link_libraries(PhFogRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhFogRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhFogRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhGaussianSplatRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhGaussianSplatRenderTest.cpp)
target_link_libraries(PhGaussianSplatRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhGaussianSplatRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhGaussianSplatRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhSimulatedCameraRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSimulatedCameraRenderTest.cpp)

target_link_libraries(PhSimulatedCameraRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSimulatedCameraRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhSimulatedCameraRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhSvgLayerRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSvgLayerRenderTest.cpp)
target_link_libraries(PhSvgLayerRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhSvgLayerRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhSvgLayerRenderTest PROPERTIES ${PH_GPU_TEST})
add_executable(PhLottieLayerRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhLottieLayerRenderTest.cpp)
# miniz writes the archives.
target_link_libraries(PhLottieLayerRenderTest PRIVATE PhEngine miniz::miniz GTest::gtest GTest::gtest_main)
set_target_properties(PhLottieLayerRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhLottieLayerRenderTest PROPERTIES ${PH_GPU_TEST})
add_executable(PhDrawingLayerRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhDrawingLayerRenderTest.cpp)
target_link_libraries(PhDrawingLayerRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhDrawingLayerRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhDrawingLayerRenderTest PROPERTIES ${PH_GPU_TEST})
add_executable(PhGroupLayerRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhGroupLayerRenderTest.cpp)
target_link_libraries(PhGroupLayerRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhGroupLayerRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhGroupLayerRenderTest PROPERTIES ${PH_GPU_TEST})
add_executable(PhMotionBlurLayerRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMotionBlurLayerRenderTest.cpp)
target_link_libraries(PhMotionBlurLayerRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhMotionBlurLayerRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhMotionBlurLayerRenderTest PROPERTIES ${PH_GPU_TEST})
add_executable(PhWipeLayerRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhWipeLayerRenderTest.cpp)
target_link_libraries(PhWipeLayerRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhWipeLayerRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhWipeLayerRenderTest PROPERTIES ${PH_GPU_TEST})
add_executable(PhShineLayerRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhShineLayerRenderTest.cpp)
target_link_libraries(PhShineLayerRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhShineLayerRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhShineLayerRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhTemporalAntialiasRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTemporalAntialiasRenderTest.cpp)
target_link_libraries(PhTemporalAntialiasRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhTemporalAntialiasRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhTemporalAntialiasRenderTest PROPERTIES ${PH_GPU_TEST})
add_executable(PhScreenReflectionsRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhScreenReflectionsRenderTest.cpp)
target_link_libraries(PhScreenReflectionsRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhScreenReflectionsRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhScreenReflectionsRenderTest PROPERTIES ${PH_GPU_TEST})
add_executable(PhBouncedLightRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhBouncedLightRenderTest.cpp)
target_link_libraries(PhBouncedLightRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhBouncedLightRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhBouncedLightRenderTest PROPERTIES ${PH_GPU_TEST})
add_executable(PhTransmissionRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTransmissionRenderTest.cpp)
target_link_libraries(PhTransmissionRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhTransmissionRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhTransmissionRenderTest PROPERTIES ${PH_GPU_TEST})
add_executable(PhSubsurfaceRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSubsurfaceRenderTest.cpp)
target_link_libraries(PhSubsurfaceRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhSubsurfaceRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhSubsurfaceRenderTest PROPERTIES ${PH_GPU_TEST})
add_executable(PhShapeLayersRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhShapeLayersRenderTest.cpp)
target_link_libraries(PhShapeLayersRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhShapeLayersRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhShapeLayersRenderTest PROPERTIES ${PH_GPU_TEST})
add_executable(PhLottieLayersRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhLottieLayersRenderTest.cpp)
target_link_libraries(PhLottieLayersRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhLottieLayersRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhLottieLayersRenderTest PROPERTIES ${PH_GPU_TEST})
add_executable(PhPathLayerRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPathLayerRenderTest.cpp)
target_link_libraries(PhPathLayerRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhPathLayerRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhPathLayerRenderTest PROPERTIES ${PH_GPU_TEST})
add_executable(PhGpuUploadsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhGpuUploadsTest.cpp)
target_link_libraries(PhGpuUploadsTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhGpuUploadsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhGpuUploadsTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhNormalMapRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhNormalMapRenderTest.cpp)

target_link_libraries(PhNormalMapRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhNormalMapRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhNormalMapRenderTest PROPERTIES ${PH_GPU_TEST})
add_executable(PhPictureAreaRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPictureAreaRenderTest.cpp)
target_link_libraries(PhPictureAreaRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhPictureAreaRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhPictureAreaRenderTest PROPERTIES ${PH_GPU_TEST})
add_executable(PhSpriteBatch2dRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSpriteBatch2dRenderTest.cpp)
target_link_libraries(PhSpriteBatch2dRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhSpriteBatch2dRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhSpriteBatch2dRenderTest PROPERTIES ${PH_GPU_TEST})
add_executable(PhGroupPictureRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhGroupPictureRenderTest.cpp)
target_link_libraries(PhGroupPictureRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhGroupPictureRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhGroupPictureRenderTest PROPERTIES ${PH_GPU_TEST})
add_executable(PhGradientRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhGradientRenderTest.cpp)
target_link_libraries(PhGradientRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhGradientRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhGradientRenderTest PROPERTIES ${PH_GPU_TEST})

add_executable(PhSimulationCacheRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSimulationCacheRenderTest.cpp)

target_link_libraries(PhSimulationCacheRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSimulationCacheRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Holds its own GPU device: one render test at a time (see the top).
ph_gtest_discover_tests(PhSimulationCacheRenderTest PROPERTIES ${PH_GPU_TEST})
