add_executable(PhResourceTest ${CMAKE_CURRENT_SOURCE_DIR}/PhResourceTest.cpp)

target_link_libraries(PhResourceTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhResourceTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

add_executable(PhFontTest ${CMAKE_CURRENT_SOURCE_DIR}/PhFontTest.cpp)

target_link_libraries(PhFontTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhFontTest PROPERTIES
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

add_executable(PhPrimitiveMesh3dTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPrimitiveMesh3dTest.cpp)

target_link_libraries(PhPrimitiveMesh3dTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhPrimitiveMesh3dTest PROPERTIES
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
ph_gtest_discover_tests(PhFontTest)
ph_gtest_discover_tests(PhPointCloudTest)
ph_gtest_discover_tests(PhPrimitiveMesh3dTest)
ph_gtest_discover_tests(PhPrimitiveMeshResourceTest)

add_executable(PhMeshSimplifyTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMeshSimplifyTest.cpp)

target_link_libraries(PhMeshSimplifyTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhMeshSimplifyTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhMeshSimplifyTest)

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

target_link_libraries(PhGltfCodecTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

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
