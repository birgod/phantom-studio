add_executable(PhThumbnailTest ${CMAKE_CURRENT_SOURCE_DIR}/PhThumbnailTest.cpp)

target_link_libraries(PhThumbnailTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhThumbnailTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhThumbnailTest)

add_executable(PhAssetServerTest ${CMAKE_CURRENT_SOURCE_DIR}/PhAssetServerTest.cpp)

target_link_libraries(PhAssetServerTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhAssetServerTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhAssetServerTest)

add_executable(PhAssetTypeDescTest ${CMAKE_CURRENT_SOURCE_DIR}/PhAssetTypeDescTest.cpp)

target_link_libraries(PhAssetTypeDescTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhAssetTypeDescTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhAssetTypeDescTest)
