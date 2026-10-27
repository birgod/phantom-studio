add_executable(PhantomSpoutTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomSpoutTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhSpoutBridge.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhSpoutOutputTarget.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhSpoutReceiver.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhSpoutSenders.cpp
)

target_include_directories(PhantomSpoutTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
)

target_compile_definitions(PhantomSpoutTest PRIVATE NOMINMAX)

target_link_libraries(PhantomSpoutTest PRIVATE
    PhEngine
    Spout2::SpoutDX
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhantomSpoutTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Senders are named system-wide; two runs at once would see each other's.
ph_gtest_discover_tests(PhantomSpoutTest PROPERTIES RUN_SERIAL TRUE)
