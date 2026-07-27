add_executable(PhVariantTest ${CMAKE_CURRENT_SOURCE_DIR}/PhVariantTest.cpp)
add_executable(PhTypeTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTypeTest.cpp)
add_executable(PhTypeChainTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTypeChainTest.cpp)
add_executable(PhCodecRegistryTest ${CMAKE_CURRENT_SOURCE_DIR}/PhCodecRegistryTest.cpp)
add_executable(PhObjectTest ${CMAKE_CURRENT_SOURCE_DIR}/PhObjectTest.cpp)
add_executable(PhImageTest ${CMAKE_CURRENT_SOURCE_DIR}/PhImageTest.cpp)
add_executable(PhImageOpsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhImageOpsTest.cpp)
add_executable(PhTensorTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTensorTest.cpp)
add_executable(PhBase64Test ${CMAKE_CURRENT_SOURCE_DIR}/PhBase64Test.cpp)
add_executable(PhStringTest ${CMAKE_CURRENT_SOURCE_DIR}/PhStringTest.cpp)
add_executable(PhScriptingServerTest ${CMAKE_CURRENT_SOURCE_DIR}/PhScriptingServerTest.cpp)
add_executable(PhConsoleServerTest ${CMAKE_CURRENT_SOURCE_DIR}/PhConsoleServerTest.cpp)
add_executable(PhPluginServerTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPluginServerTest.cpp)

target_link_libraries(PhVariantTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhTypeTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhTypeChainTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhCodecRegistryTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhObjectTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhImageTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhImageOpsTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhTensorTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhBase64Test PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhStringTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhScriptingServerTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhConsoleServerTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhPluginServerTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhVariantTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhTypeTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhTypeChainTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhCodecRegistryTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhObjectTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhImageTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhImageOpsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhTensorTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhBase64Test PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhStringTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhScriptingServerTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhConsoleServerTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhPluginServerTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhVariantTest)
ph_gtest_discover_tests(PhTypeTest)
ph_gtest_discover_tests(PhTypeChainTest)
ph_gtest_discover_tests(PhCodecRegistryTest)
ph_gtest_discover_tests(PhObjectTest)
ph_gtest_discover_tests(PhImageTest)
ph_gtest_discover_tests(PhImageOpsTest)
ph_gtest_discover_tests(PhTensorTest)
ph_gtest_discover_tests(PhBase64Test)
ph_gtest_discover_tests(PhStringTest)
ph_gtest_discover_tests(PhScriptingServerTest)
ph_gtest_discover_tests(PhConsoleServerTest)
ph_gtest_discover_tests(PhPluginServerTest)

add_executable(PhProjectFileTest ${CMAKE_CURRENT_SOURCE_DIR}/PhProjectFileTest.cpp)

target_link_libraries(PhProjectFileTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhProjectFileTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhProjectFileTest)
