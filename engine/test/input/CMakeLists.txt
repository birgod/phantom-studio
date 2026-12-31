add_executable(PhInputTest ${CMAKE_CURRENT_SOURCE_DIR}/PhInputTest.cpp)

# SDL's types and constants only: its functions are the engine's, hidden in it.
target_link_libraries(PhInputTest PRIVATE PhEngine SDL3::Headers GTest::gtest GTest::gtest_main)
if(APPLE)
    # A window to click on is AppKit's: the test is compiled as Objective-C++.
    set_source_files_properties(
        ${CMAKE_CURRENT_SOURCE_DIR}/PhInputTest.cpp
        PROPERTIES COMPILE_OPTIONS "-xobjective-c++;-fobjc-arc")
    target_link_libraries(PhInputTest PRIVATE "-framework AppKit")
endif()

set_target_properties(PhInputTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhInputTest)

add_executable(PhPanelInputTest ${CMAKE_CURRENT_SOURCE_DIR}/PhPanelInputTest.cpp)

# SDL's types and constants only: its functions are the engine's, hidden in it.
target_link_libraries(PhPanelInputTest PRIVATE PhEngine SDL3::Headers GTest::gtest GTest::gtest_main)
if(APPLE)
    target_link_libraries(PhPanelInputTest PRIVATE "-framework CoreFoundation")
endif()

set_target_properties(PhPanelInputTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhPanelInputTest)
