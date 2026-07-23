add_executable(PhantomJetsonTest ${CMAKE_CURRENT_SOURCE_DIR}/PhantomJetsonTest.cpp)

target_include_directories(PhantomJetsonTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
    ${CMAKE_SOURCE_DIR}/plugins/PhantomCPeriphery/src
)

target_link_libraries(PhantomJetsonTest PRIVATE
    PhantomJetson
    PhantomCPeriphery
    PhEngine
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhantomJetsonTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhantomJetsonTest)
