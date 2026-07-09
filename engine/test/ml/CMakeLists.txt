add_executable(PhMlServerTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMlServerTest.cpp)
add_executable(PhModelInferTest ${CMAKE_CURRENT_SOURCE_DIR}/PhModelInferTest.cpp)
add_executable(PhTrainNodeTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTrainNodeTest.cpp)

target_link_libraries(PhMlServerTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhModelInferTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhTrainNodeTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhMlServerTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhModelInferTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

set_target_properties(PhTrainNodeTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhMlServerTest)
ph_gtest_discover_tests(PhModelInferTest)
ph_gtest_discover_tests(PhTrainNodeTest)
