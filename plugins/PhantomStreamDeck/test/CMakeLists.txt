add_executable(PhantomStreamDeckTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomStreamDeckTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhStreamDeck.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhStreamDeckDrawing.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhStreamDeckHid.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhStreamDeckNodes.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhStreamDeckResource.cpp
)

target_include_directories(PhantomStreamDeckTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomStreamDeckTest PRIVATE PhEngine GTest::gtest GTest::gtest_main
    ${PH_STREAMDECK_HIDAPI})

set_target_properties(PhantomStreamDeckTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module (a
# Windows plugin exports nothing).
add_dependencies(PhantomStreamDeckTest PhantomStreamDeck)

ph_gtest_discover_tests(PhantomStreamDeckTest)
