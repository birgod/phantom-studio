add_executable(PhPreviewTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPreviewTest.cpp)

target_link_libraries(PhPreviewTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhPreviewTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhPreviewTest)

add_executable(PhAssetServerTest ${CMAKE_CURRENT_SOURCE_DIR}/PhAssetServerTest.cpp)

target_link_libraries(PhAssetServerTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhAssetServerTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhAssetServerTest)

add_executable(PhAssetSourceServerTest ${CMAKE_CURRENT_SOURCE_DIR}/PhAssetSourceServerTest.cpp)

# miniz writes the archives of its site.
target_link_libraries(PhAssetSourceServerTest PRIVATE PhEngine miniz::miniz GTest::gtest GTest::gtest_main)

set_target_properties(PhAssetSourceServerTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhAssetSourceServerTest)

add_executable(PhOnlineAssetRequestsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhOnlineAssetRequestsTest.cpp)

target_link_libraries(PhOnlineAssetRequestsTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhOnlineAssetRequestsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhOnlineAssetRequestsTest)

add_executable(PhAssetTypeDescTest ${CMAKE_CURRENT_SOURCE_DIR}/PhAssetTypeDescTest.cpp)

target_link_libraries(PhAssetTypeDescTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhAssetTypeDescTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhAssetTypeDescTest)

add_executable(PhFontAssetsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhFontAssetsTest.cpp)

target_link_libraries(PhFontAssetsTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhFontAssetsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhFontAssetsTest)
