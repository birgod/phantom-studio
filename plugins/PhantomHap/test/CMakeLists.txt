add_executable(PhantomHapTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomHapTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhHapDecoder.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhHapFormat.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhHapPlugin.cpp
)

target_include_directories(PhantomHapTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
)

target_link_libraries(PhantomHapTest PRIVATE
    PhEngine
    hap
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhantomHapTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhantomHapTest)
