add_executable(PhLighting3dTest ${CMAKE_CURRENT_SOURCE_DIR}/PhLighting3dTest.cpp)

target_link_libraries(PhLighting3dTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhLighting3dTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhLighting3dTest)


add_executable(PhMeshProjectionTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMeshProjectionTest.cpp)

target_link_libraries(PhMeshProjectionTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhMeshProjectionTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhMeshProjectionTest)


add_executable(PhColorAdjustTest ${CMAKE_CURRENT_SOURCE_DIR}/PhColorAdjustTest.cpp)

target_link_libraries(PhColorAdjustTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhColorAdjustTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhColorAdjustTest)

add_executable(PhColorLookTest ${CMAKE_CURRENT_SOURCE_DIR}/PhColorLookTest.cpp)

target_link_libraries(PhColorLookTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhColorLookTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhColorLookTest)


add_executable(PhStrokeTextTest ${CMAKE_CURRENT_SOURCE_DIR}/PhStrokeTextTest.cpp)

target_link_libraries(PhStrokeTextTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhStrokeTextTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhStrokeTextTest)

add_executable(PhDrawingTest ${CMAKE_CURRENT_SOURCE_DIR}/PhDrawingTest.cpp)

target_link_libraries(PhDrawingTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhDrawingTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhDrawingTest)

add_executable(PhPictureColorSpaceTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPictureColorSpaceTest.cpp)

target_link_libraries(PhPictureColorSpaceTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhPictureColorSpaceTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhPictureColorSpaceTest)

add_executable(PhMovieColorSpaceTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMovieColorSpaceTest.cpp)

target_link_libraries(PhMovieColorSpaceTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhMovieColorSpaceTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhMovieColorSpaceTest)


add_executable(PhSpriteSheetTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSpriteSheetTest.cpp)

target_link_libraries(PhSpriteSheetTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSpriteSheetTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSpriteSheetTest)


add_executable(PhPicturesShownTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPicturesShownTest.cpp)

target_link_libraries(PhPicturesShownTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhPicturesShownTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhPicturesShownTest)
