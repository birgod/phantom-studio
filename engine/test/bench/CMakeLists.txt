# Timings, run by hand (see PhEngineBench.cpp); not part of the test suite.
add_executable(PhEngineBench ${CMAKE_CURRENT_SOURCE_DIR}/PhEngineBench.cpp)
target_link_libraries(PhEngineBench PRIVATE PhEngine)
set_target_properties(PhEngineBench PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# What loading a resource costs, and on which thread; run by hand.
add_executable(PhResourceProbe ${CMAKE_CURRENT_SOURCE_DIR}/PhResourceProbe.cpp)
target_link_libraries(PhResourceProbe PRIVATE PhEngine)
set_target_properties(PhResourceProbe PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# What a step of a scene with a model in it costs; run by hand.
add_executable(PhSceneBench ${CMAKE_CURRENT_SOURCE_DIR}/PhSceneBench.cpp)
target_link_libraries(PhSceneBench PRIVATE PhEngine)
set_target_properties(PhSceneBench PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# What a frame's passes cost on the GPU; run by hand.
add_executable(PhGpuBench ${CMAKE_CURRENT_SOURCE_DIR}/PhGpuBench.cpp)
target_link_libraries(PhGpuBench PRIVATE PhEngine)
set_target_properties(PhGpuBench PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# What the editor's views of composites and 2D scenes cost; run by hand.
add_executable(Ph2dBench ${CMAKE_CURRENT_SOURCE_DIR}/Ph2dBench.cpp)
target_link_libraries(Ph2dBench PRIVATE PhEngine)
set_target_properties(Ph2dBench PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)