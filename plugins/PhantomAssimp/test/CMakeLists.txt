file(GLOB PH_ASSIMP_PLUGIN_SOURCES CONFIGURE_DEPENDS
     ${CMAKE_CURRENT_SOURCE_DIR}/../src/*.cpp)

# The plugin's sources rather than its module: a plugin module on Windows
# exports nothing to link against.
add_executable(PhantomAssimpTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomAssimpTest.cpp
    ${PH_ASSIMP_PLUGIN_SOURCES}
)

target_include_directories(PhantomAssimpTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
)

target_link_libraries(PhantomAssimpTest PRIVATE
    PhEngine
    assimp::assimp
    GTest::gtest
    GTest::gtest_main
)

# Built with it, so the test cannot pass against code the module does not
# contain.
add_dependencies(PhantomAssimpTest PhantomAssimp)

set_target_properties(PhantomAssimpTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhantomAssimpTest)
