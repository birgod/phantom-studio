add_executable(PhFileTest ${CMAKE_CURRENT_SOURCE_DIR}/PhFileTest.cpp)

target_link_libraries(PhFileTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhFileTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhFileTest)

add_executable(PhThreadTest ${CMAKE_CURRENT_SOURCE_DIR}/PhThreadTest.cpp)

target_link_libraries(PhThreadTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhThreadTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhThreadTest)

add_executable(PhProcessTest ${CMAKE_CURRENT_SOURCE_DIR}/PhProcessTest.cpp)

target_link_libraries(PhProcessTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhProcessTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhProcessTest)

add_executable(PhDisplayTest ${CMAKE_CURRENT_SOURCE_DIR}/PhDisplayTest.cpp)

target_link_libraries(PhDisplayTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhDisplayTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhDisplayTest)

add_executable(PhSharedMemoryTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSharedMemoryTest.cpp)

target_link_libraries(PhSharedMemoryTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSharedMemoryTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSharedMemoryTest)

add_executable(PhEnvironmentTest ${CMAKE_CURRENT_SOURCE_DIR}/PhEnvironmentTest.cpp)

target_link_libraries(PhEnvironmentTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhEnvironmentTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhEnvironmentTest)

add_executable(PhSignalRoutingTest ${CMAKE_CURRENT_SOURCE_DIR}/PhSignalRoutingTest.cpp)

target_link_libraries(PhSignalRoutingTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhSignalRoutingTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhSignalRoutingTest)

add_executable(PhMemoryTest ${CMAKE_CURRENT_SOURCE_DIR}/PhMemoryTest.cpp)

target_link_libraries(PhMemoryTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhMemoryTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhMemoryTest)

add_executable(PhZipFileTest ${CMAKE_CURRENT_SOURCE_DIR}/PhZipFileTest.cpp)

# miniz writes the archives.
target_link_libraries(PhZipFileTest PRIVATE PhEngine miniz::miniz GTest::gtest GTest::gtest_main)

set_target_properties(PhZipFileTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhZipFileTest)

add_executable(PhFolderWatchTest ${CMAKE_CURRENT_SOURCE_DIR}/PhFolderWatchTest.cpp)

target_link_libraries(PhFolderWatchTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhFolderWatchTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhFolderWatchTest)

add_executable(PhFileSequenceTest ${CMAKE_CURRENT_SOURCE_DIR}/PhFileSequenceTest.cpp)

target_link_libraries(PhFileSequenceTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhFileSequenceTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhFileSequenceTest)
