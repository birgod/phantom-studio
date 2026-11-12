add_executable(PhantomZeroMQTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomZeroMQTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhZmq.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhZmqNodes.cpp
)

target_include_directories(PhantomZeroMQTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomZeroMQTest PRIVATE PhEngine GTest::gtest GTest::gtest_main
    ${PH_ZEROMQ_TARGET})

set_target_properties(PhantomZeroMQTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module (a
# Windows plugin exports nothing).
add_dependencies(PhantomZeroMQTest PhantomZeroMQ)

ph_gtest_discover_tests(PhantomZeroMQTest)
