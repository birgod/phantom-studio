add_executable(PhantomAXISTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomAxisTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhAxisAuth.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhAxisMjpeg.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhAxisClient.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhAxisOptics.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhAxisEvents.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhAxisEventsNode.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhAxisSettings.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhAxisCameraResource.cpp
)

target_include_directories(PhantomAXISTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomAXISTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhantomAXISTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module (a
# Windows plugin exports nothing).
add_dependencies(PhantomAXISTest PhantomAXIS)

ph_gtest_discover_tests(PhantomAXISTest)
