add_executable(PhCanvasOutputTest ${CMAKE_CURRENT_SOURCE_DIR}/PhCanvasOutputTest.cpp)

target_link_libraries(PhCanvasOutputTest PRIVATE
    PhEngine
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhCanvasOutputTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhCanvasOutputTest)

add_executable(PhOutputSceneTest ${CMAKE_CURRENT_SOURCE_DIR}/PhOutputSceneTest.cpp)

target_link_libraries(PhOutputSceneTest PRIVATE
    PhEngine
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhOutputSceneTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhOutputSceneTest PROPERTIES RUN_SERIAL TRUE)

add_executable(PhOutputBindingsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhOutputBindingsTest.cpp)

target_link_libraries(PhOutputBindingsTest PRIVATE
    PhEngine
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhOutputBindingsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhOutputBindingsTest PROPERTIES RUN_SERIAL TRUE)

add_executable(PhWindowOutputResourceTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhWindowOutputResourceTest.cpp)

target_link_libraries(PhWindowOutputResourceTest PRIVATE
    PhEngine
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhWindowOutputResourceTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhWindowOutputResourceTest)

add_executable(PhDisplayClockTest ${CMAKE_CURRENT_SOURCE_DIR}/PhDisplayClockTest.cpp)

target_link_libraries(PhDisplayClockTest PRIVATE
    PhEngine
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhDisplayClockTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhDisplayClockTest)


add_executable(PhCompositeWindowTest ${CMAKE_CURRENT_SOURCE_DIR}/PhCompositeWindowTest.cpp)

target_link_libraries(PhCompositeWindowTest PRIVATE
    PhEngine
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhCompositeWindowTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Opens a window on the primary display.
ph_gtest_discover_tests(PhCompositeWindowTest PROPERTIES RUN_SERIAL TRUE)
add_executable(PhMovieFlowTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMovieFlowTest.cpp)

target_link_libraries(PhMovieFlowTest PRIVATE
    PhEngine
    miniz::miniz
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhMovieFlowTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhMovieFlowTest)

add_executable(PhMovieRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMovieRenderTest.cpp)

target_link_libraries(PhMovieRenderTest PRIVATE
    PhEngine
    miniz::miniz
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhMovieRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhMovieRenderTest)

add_executable(PhSiteSetupTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSiteSetupTest.cpp)

target_link_libraries(PhSiteSetupTest PRIVATE
    PhEngine
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhSiteSetupTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSiteSetupTest)

add_executable(PhProResTest ${CMAKE_CURRENT_SOURCE_DIR}/PhProResTest.cpp)

target_link_libraries(PhProResTest PRIVATE
    PhEngine
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhProResTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhProResTest)

add_executable(PhNamedValueTest ${CMAKE_CURRENT_SOURCE_DIR}/PhNamedValueTest.cpp)

target_link_libraries(PhNamedValueTest PRIVATE
    PhEngine
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhNamedValueTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhNamedValueTest)

add_executable(PhVariationsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhVariationsTest.cpp)

target_link_libraries(PhVariationsTest PRIVATE
    PhEngine
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhVariationsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhVariationsTest)
