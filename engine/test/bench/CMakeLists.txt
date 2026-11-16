# Timings, run by hand (see PhEngineBench.cpp); not part of the test suite.
add_executable(PhEngineBench ${CMAKE_CURRENT_SOURCE_DIR}/PhEngineBench.cpp)
target_link_libraries(PhEngineBench PRIVATE PhEngine)
set_target_properties(PhEngineBench PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
