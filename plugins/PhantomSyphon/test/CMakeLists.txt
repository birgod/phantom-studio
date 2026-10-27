set(SYPHON_TEST_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomSyphonTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhSyphonOutputTarget.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhSyphonReceiver.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhSyphonServers.cpp
)

add_executable(PhantomSyphonTest
    ${SYPHON_TEST_SOURCES}
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhSyphonSurface.cpp
)

# Source properties are per directory: the plugin's own say the same in its.
set_source_files_properties(${SYPHON_TEST_SOURCES} PROPERTIES
    COMPILE_OPTIONS "-xobjective-c++;-fobjc-arc")

target_include_directories(PhantomSyphonTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
)

target_link_libraries(PhantomSyphonTest PRIVATE
    PhEngine
    syphon::syphon
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhantomSyphonTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Servers are announced system-wide; two runs at once would see each other's.
ph_gtest_discover_tests(PhantomSyphonTest PROPERTIES RUN_SERIAL TRUE)
