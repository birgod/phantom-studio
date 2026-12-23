add_executable(PhantomPJLinkTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomPJLinkTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPjLink.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPjLinkNode.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPjLinkResource.cpp
)

target_include_directories(PhantomPJLinkTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomPJLinkTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhantomPJLinkTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module (a
# Windows plugin exports nothing).
add_dependencies(PhantomPJLinkTest PhantomPJLink)

ph_gtest_discover_tests(PhantomPJLinkTest)
