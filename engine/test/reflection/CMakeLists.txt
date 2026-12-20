add_executable(PhReflectionCoverageTest ${CMAKE_CURRENT_SOURCE_DIR}/PhReflectionCoverageTest.cpp)
add_executable(PhModuleTest ${CMAKE_CURRENT_SOURCE_DIR}/PhModuleTest.cpp)

target_link_libraries(PhReflectionCoverageTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhModuleTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhReflectionCoverageTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhModuleTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhReflectionCoverageTest)
ph_gtest_discover_tests(PhModuleTest)

add_executable(PhSourceLayoutTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSourceLayoutTest.cpp)

target_link_libraries(PhSourceLayoutTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

# Reads the source tree (folder == declared category, settings domain == the
# engine/editor split), so it needs both paths.
target_compile_definitions(PhSourceLayoutTest PRIVATE
    PH_ENGINE_SOURCE_DIR="${CMAKE_SOURCE_DIR}/engine/src"
    PH_EDITOR_SOURCE_DIR="${CMAKE_SOURCE_DIR}/editor/src")

set_target_properties(PhSourceLayoutTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSourceLayoutTest)

add_executable(PhDynamicTypeTest ${CMAKE_CURRENT_SOURCE_DIR}/PhDynamicTypeTest.cpp)
target_link_libraries(PhDynamicTypeTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhDynamicTypeTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhDynamicTypeTest)

add_executable(PhApiSnapshotTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhApiSnapshotTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhApiSnapshot.cpp)
target_link_libraries(PhApiSnapshotTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
# The committed snapshot is compared with what this build registers.
target_compile_definitions(PhApiSnapshotTest PRIVATE
    PH_API_SNAPSHOT_FILE="${CMAKE_CURRENT_SOURCE_DIR}/data/PhEngine.api")
set_target_properties(PhApiSnapshotTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhApiSnapshotTest)

add_executable(PhVariantCastTest ${CMAKE_CURRENT_SOURCE_DIR}/PhVariantCastTest.cpp)
target_link_libraries(PhVariantCastTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhVariantCastTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhVariantCastTest)

add_executable(PhRegistrationTest ${CMAKE_CURRENT_SOURCE_DIR}/PhRegistrationTest.cpp)
target_link_libraries(PhRegistrationTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhRegistrationTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhRegistrationTest)
