# The plugin's sources too, as the tests of the others have it: a module exports
# nothing but its entry.
file(GLOB PH_CYCLES_PLUGIN_SOURCES CONFIGURE_DEPENDS
     ${CMAKE_CURRENT_SOURCE_DIR}/../src/*.cpp)

add_executable(PhantomCyclesTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomCyclesTest.cpp
    ${PH_CYCLES_PLUGIN_SOURCES}
)
target_include_directories(PhantomCyclesTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src)
set_target_properties(PhantomCyclesTest PROPERTIES PH_NO_SHARED_PCH ON)
# The bundle's kernels.
target_compile_definitions(PhantomCyclesTest PRIVATE
    PH_CYCLES_KERNELS="$<TARGET_FILE_DIR:PhantomCycles>/cycles")
target_link_libraries(PhantomCyclesTest PRIVATE
    PhEngine cycles::cycles GTest::gtest GTest::gtest_main)
add_dependencies(PhantomCyclesTest PhantomCycles)

set_target_properties(PhantomCyclesTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhantomCyclesTest)
