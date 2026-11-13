add_executable(PhantomFastDDSTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomFastDDSTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhDdsDomain.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhDdsIdl.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhDdsJson.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhDdsModule.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhDdsNodes.cpp
)

target_include_directories(PhantomFastDDSTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomFastDDSTest PRIVATE PhEngine GTest::gtest GTest::gtest_main
    fastdds)

set_target_properties(PhantomFastDDSTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module (a
# Windows plugin exports nothing).
add_dependencies(PhantomFastDDSTest PhantomFastDDS)

ph_gtest_discover_tests(PhantomFastDDSTest)
