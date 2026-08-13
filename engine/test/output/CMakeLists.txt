add_executable(PhCanvasOutputTest ${CMAKE_CURRENT_SOURCE_DIR}/PhCanvasOutputTest.cpp)

target_link_libraries(PhCanvasOutputTest PRIVATE
    PhEngine
    SDL3::SDL3
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhCanvasOutputTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhCanvasOutputTest)

add_executable(PhOutputSettingsTest ${CMAKE_CURRENT_SOURCE_DIR}/PhOutputSettingsTest.cpp)

target_link_libraries(PhOutputSettingsTest PRIVATE
    PhEngine
    SDL3::SDL3
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhOutputSettingsTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhOutputSettingsTest PROPERTIES RUN_SERIAL TRUE)
