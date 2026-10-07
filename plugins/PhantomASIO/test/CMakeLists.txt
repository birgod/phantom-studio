# Only the sources that do not touch Windows or the SDK: see ../CMakeLists.txt.
add_executable(PhantomASIOTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomASIOTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhAsioSamples.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhAsioStream.cpp
)

target_include_directories(PhantomASIOTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
)

target_link_libraries(PhantomASIOTest PRIVATE
    PhEngine
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhantomASIOTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhantomASIOTest)
