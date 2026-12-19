add_executable(PhMlBackendTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMlBackendTest.cpp)
add_executable(PhModelInferTest ${CMAKE_CURRENT_SOURCE_DIR}/PhModelInferTest.cpp)
add_executable(PhTrainNodeTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTrainNodeTest.cpp)

target_link_libraries(PhMlBackendTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhModelInferTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
target_link_libraries(PhTrainNodeTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhMlBackendTest PROPERTIES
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

ph_gtest_discover_tests(PhMlBackendTest)
ph_gtest_discover_tests(PhModelInferTest)
ph_gtest_discover_tests(PhTrainNodeTest)

add_executable(PhLocomotionPolicyTest ${CMAKE_CURRENT_SOURCE_DIR}/PhLocomotionPolicyTest.cpp)
target_include_directories(PhLocomotionPolicyTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(PhLocomotionPolicyTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhLocomotionPolicyTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhLocomotionPolicyTest)

add_executable(PhTensorTest ${CMAKE_CURRENT_SOURCE_DIR}/PhTensorTest.cpp)
target_link_libraries(PhTensorTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)
set_target_properties(PhTensorTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_gtest_discover_tests(PhTensorTest)
