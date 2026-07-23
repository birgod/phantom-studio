add_executable(PhantomRaspberryPiTest ${CMAKE_CURRENT_SOURCE_DIR}/PhantomRaspberryPiTest.cpp)

target_include_directories(PhantomRaspberryPiTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
    ${CMAKE_SOURCE_DIR}/plugins/PhantomCPeriphery/src
)

target_link_libraries(PhantomRaspberryPiTest PRIVATE
    PhantomRaspberryPi
    PhantomCPeriphery
    PhEngine
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhantomRaspberryPiTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhantomRaspberryPiTest)
