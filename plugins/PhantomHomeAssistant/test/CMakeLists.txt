add_executable(PhantomHomeAssistantTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomHomeAssistantTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhHomeAssistant.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhHomeAssistantLogin.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhHomeAssistantNodes.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhHomeAssistantResource.cpp
)

target_include_directories(PhantomHomeAssistantTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomHomeAssistantTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhantomHomeAssistantTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module (a
# Windows plugin exports nothing).
add_dependencies(PhantomHomeAssistantTest PhantomHomeAssistant)

ph_gtest_discover_tests(PhantomHomeAssistantTest)
