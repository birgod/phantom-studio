add_executable(PhantomSoundFontTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomSoundFontTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhSoundFont.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhSoundFontPlayerNode.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhSoundFontResource.cpp
)

target_include_directories(PhantomSoundFontTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomSoundFontTest PRIVATE PhEngine GTest::gtest GTest::gtest_main
    tinysoundfont::tinysoundfont)

set_target_properties(PhantomSoundFontTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module (a
# Windows plugin exports nothing).
add_dependencies(PhantomSoundFontTest PhantomSoundFont)

ph_gtest_discover_tests(PhantomSoundFontTest)
