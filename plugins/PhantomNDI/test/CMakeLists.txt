add_executable(PhantomNDITest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomNDITest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhNdiOutputTarget.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhNdiReceiver.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhNdiSources.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhNdiRuntime.cpp
)

target_include_directories(PhantomNDITest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
    ${NDI_INCLUDE_DIR}
)

target_link_libraries(PhantomNDITest PRIVATE
    PhEngine
    ${NDI_LIBRARY}
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhantomNDITest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Opens a real sender and a real finder; two at once confuse each other.
ph_gtest_discover_tests(PhantomNDITest PROPERTIES RUN_SERIAL TRUE)
