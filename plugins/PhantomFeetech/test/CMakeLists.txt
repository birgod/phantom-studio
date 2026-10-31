add_executable(PhantomFeetechTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomFeetechTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhStsProtocol.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhStsBus.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhFeetechServos.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhFeetechBusResource.cpp
)

target_include_directories(PhantomFeetechTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomFeetechTest PRIVATE
    PhEngine
    GTest::gtest
    GTest::gtest_main
    ${CMAKE_DL_LIBS}
)

target_compile_definitions(PhantomFeetechTest PRIVATE
    PH_FEETECH_GUARD="$<TARGET_FILE:PhFeetechGuard>")

set_target_properties(PhantomFeetechTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module (a
# Windows plugin exports nothing); built with it, so they cannot drift apart.
add_dependencies(PhantomFeetechTest PhantomFeetech)

ph_gtest_discover_tests(PhantomFeetechTest)
