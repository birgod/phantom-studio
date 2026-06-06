add_executable(PhScene3dTest ${CMAKE_CURRENT_SOURCE_DIR}/PhScene3dTest.cpp)

target_link_libraries(PhScene3dTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhScene3dTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    PDB_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

add_executable(PhGraphSceneTest ${CMAKE_CURRENT_SOURCE_DIR}/PhGraphSceneTest.cpp)

target_link_libraries(PhGraphSceneTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhGraphSceneTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    PDB_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

include(GoogleTest)
gtest_discover_tests(PhScene3dTest)
gtest_discover_tests(PhGraphSceneTest)
