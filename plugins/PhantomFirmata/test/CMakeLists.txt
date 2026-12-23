add_executable(PhantomFirmataTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomFirmataTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhFirmata.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhFirmataBoard.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhFirmataBoardResource.cpp
)

target_include_directories(PhantomFirmataTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomFirmataTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhantomFirmataTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module (a
# Windows plugin exports nothing).
add_dependencies(PhantomFirmataTest PhantomFirmata)

ph_gtest_discover_tests(PhantomFirmataTest)
