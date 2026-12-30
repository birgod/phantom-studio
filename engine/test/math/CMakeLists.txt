add_executable(PhMatrixTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMatrixTest.cpp)
add_executable(PhVectorTest ${CMAKE_CURRENT_SOURCE_DIR}/PhVectorTest.cpp)
add_executable(PhQuaternionTest ${CMAKE_CURRENT_SOURCE_DIR}/PhQuaternionTest.cpp)
add_executable(PhTransformTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTransformTest.cpp)
add_executable(PhRandomTest ${CMAKE_CURRENT_SOURCE_DIR}/PhRandomTest.cpp)
add_executable(PhPolylineTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPolylineTest.cpp)
add_executable(PhSplineTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSplineTest.cpp)
add_executable(PhTweenTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTweenTest.cpp)
add_executable(PhRectTest ${CMAKE_CURRENT_SOURCE_DIR}/PhRectTest.cpp)
add_executable(PhCameraIntrinsicsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhCameraIntrinsicsTest.cpp)
add_executable(PhExpressionTest ${CMAKE_CURRENT_SOURCE_DIR}/PhExpressionTest.cpp)

target_link_libraries(PhMatrixTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhVectorTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhQuaternionTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhTransformTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhRandomTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhPolylineTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhSplineTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhTweenTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhRectTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhCameraIntrinsicsTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhExpressionTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhMatrixTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhVectorTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhQuaternionTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhTransformTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhRandomTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhPolylineTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhSplineTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhTweenTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhRectTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhCameraIntrinsicsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
set_target_properties(PhExpressionTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhMatrixTest)
ph_gtest_discover_tests(PhVectorTest)
ph_gtest_discover_tests(PhQuaternionTest)
ph_gtest_discover_tests(PhTransformTest)
ph_gtest_discover_tests(PhRandomTest)
ph_gtest_discover_tests(PhPolylineTest)
ph_gtest_discover_tests(PhSplineTest)
ph_gtest_discover_tests(PhTweenTest)
ph_gtest_discover_tests(PhRectTest)
ph_gtest_discover_tests(PhCameraIntrinsicsTest)
ph_gtest_discover_tests(PhExpressionTest)

add_executable(PhViewSidesTest ${CMAKE_CURRENT_SOURCE_DIR}/PhViewSidesTest.cpp)

target_link_libraries(PhViewSidesTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhViewSidesTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhViewSidesTest)

add_executable(PhBoxTreeTest ${CMAKE_CURRENT_SOURCE_DIR}/PhBoxTreeTest.cpp)

target_link_libraries(PhBoxTreeTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhBoxTreeTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhBoxTreeTest)
