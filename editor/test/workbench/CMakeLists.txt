add_executable(PhWorkbenchStackTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhWorkbenchStackTest.cpp)

target_link_libraries(PhWorkbenchStackTest PRIVATE
    PhEditor Qt6::Widgets GTest::gtest)

set_target_properties(PhWorkbenchStackTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
ph_test_use_offscreen_platform(PhWorkbenchStackTest)

ph_gtest_discover_tests(PhWorkbenchStackTest)

# What Home points at when it comes up, and the keys from there.
find_package(Qt6 REQUIRED COMPONENTS Test)
add_executable(PhHomeWorkbenchTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhHomeWorkbenchTest.cpp)
target_link_libraries(PhHomeWorkbenchTest PRIVATE
    PhEditor Qt6::Quick Qt6::Test GTest::gtest)
set_target_properties(PhHomeWorkbenchTest PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}")
ph_test_use_offscreen_platform(PhHomeWorkbenchTest)
ph_gtest_discover_tests(PhHomeWorkbenchTest)

# QFlexDock is static in PhEditor, and this has it too. Only Linux has the two
# be one: elsewhere the window's docking would be of a class the editor's is not.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(PhDockWorkbenchesTest
        ${CMAKE_CURRENT_SOURCE_DIR}/PhDockWorkbenchesTest.cpp)

    target_link_libraries(PhDockWorkbenchesTest PRIVATE
        PhEditor QFlexDock::QFlexDock Qt6::Widgets GTest::gtest)

    set_target_properties(PhDockWorkbenchesTest PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
        RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
        PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    )
    ph_test_use_offscreen_platform(PhDockWorkbenchesTest)

    ph_gtest_discover_tests(PhDockWorkbenchesTest)
endif()
