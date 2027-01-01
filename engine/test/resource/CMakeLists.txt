add_executable(PhResourceTest ${CMAKE_CURRENT_SOURCE_DIR}/PhResourceTest.cpp)

target_link_libraries(PhResourceTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhResourceTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

add_executable(PhPointCloudTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPointCloudTest.cpp)

target_link_libraries(PhPointCloudTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhPointCloudTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

add_executable(PhPrimitiveMeshResourceTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPrimitiveMeshResourceTest.cpp)

target_link_libraries(PhPrimitiveMeshResourceTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhPrimitiveMeshResourceTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhResourceTest)
ph_gtest_discover_tests(PhPointCloudTest)
ph_gtest_discover_tests(PhPrimitiveMeshResourceTest)

add_executable(PhModelMaterialImportTest ${CMAKE_CURRENT_SOURCE_DIR}/PhModelMaterialImportTest.cpp)

target_link_libraries(PhModelMaterialImportTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhModelMaterialImportTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhModelMaterialImportTest)

add_executable(PhModelHandednessTest ${CMAKE_CURRENT_SOURCE_DIR}/PhModelHandednessTest.cpp)

target_link_libraries(PhModelHandednessTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhModelHandednessTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhModelHandednessTest)

add_executable(PhGltfCodecTest ${CMAKE_CURRENT_SOURCE_DIR}/PhGltfCodecTest.cpp)

target_link_libraries(PhGltfCodecTest PRIVATE PhEngine WebP::webp GTest::gtest GTest::gtest_main)

set_target_properties(PhGltfCodecTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhGltfCodecTest)

add_executable(PhSkinnedModelTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSkinnedModelTest.cpp)

target_link_libraries(PhSkinnedModelTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSkinnedModelTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSkinnedModelTest)

add_executable(PhCollisionShapeResourceTest ${CMAKE_CURRENT_SOURCE_DIR}/PhCollisionShapeResourceTest.cpp)

target_link_libraries(PhCollisionShapeResourceTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhCollisionShapeResourceTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhCollisionShapeResourceTest)

add_executable(PhGaussianSplatTest ${CMAKE_CURRENT_SOURCE_DIR}/PhGaussianSplatTest.cpp)
target_link_libraries(PhGaussianSplatTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhGaussianSplatTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhGaussianSplatTest)

add_executable(PhGraphResourceTest ${CMAKE_CURRENT_SOURCE_DIR}/PhGraphResourceTest.cpp)

target_link_libraries(PhGraphResourceTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhGraphResourceTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhGraphResourceTest)

add_executable(PhShaderGraphResourceTest ${CMAKE_CURRENT_SOURCE_DIR}/PhShaderGraphResourceTest.cpp)

target_link_libraries(PhShaderGraphResourceTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhShaderGraphResourceTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhShaderGraphResourceTest)

add_executable(PhParticleResourceTest ${CMAKE_CURRENT_SOURCE_DIR}/PhParticleResourceTest.cpp)

target_link_libraries(PhParticleResourceTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhParticleResourceTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhParticleResourceTest)

add_executable(PhModelPartsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhModelPartsTest.cpp)

target_link_libraries(PhModelPartsTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhModelPartsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhModelPartsTest)

add_executable(PhCookedModelTest ${CMAKE_CURRENT_SOURCE_DIR}/PhCookedModelTest.cpp)
target_link_libraries(PhCookedModelTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhCookedModelTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhCookedModelTest)

add_executable(PhModelOpacityTest ${CMAKE_CURRENT_SOURCE_DIR}/PhModelOpacityTest.cpp)
target_link_libraries(PhModelOpacityTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhModelOpacityTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhModelOpacityTest)

add_executable(PhMeshLevelStoreTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMeshLevelStoreTest.cpp)

target_link_libraries(PhMeshLevelStoreTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhMeshLevelStoreTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhMeshLevelStoreTest)

add_executable(PhMeshRaysTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMeshRaysTest.cpp)

target_link_libraries(PhMeshRaysTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhMeshRaysTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhMeshRaysTest)

add_executable(PhMovingModelTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMovingModelTest.cpp)

target_link_libraries(PhMovingModelTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhMovingModelTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhMovingModelTest)
