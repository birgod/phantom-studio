# A plugin to run. On macOS they come as bundles.
set(vst3_dir "${CMAKE_CURRENT_BINARY_DIR}/vst3")
add_library(PhTestVst3 MODULE
    TestVst3.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhVst3Host.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhVst3Ids.cpp
)
target_include_directories(PhTestVst3 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
target_link_libraries(PhTestVst3 PRIVATE vst3::pluginterfaces)
set_target_properties(PhTestVst3 PROPERTIES
    PREFIX ""
    SUFFIX ".vst3"
    BUNDLE ON
    BUNDLE_EXTENSION vst3
    LIBRARY_OUTPUT_DIRECTORY "${vst3_dir}/$<0:>"
    RUNTIME_OUTPUT_DIRECTORY "${vst3_dir}/$<0:>"
)
if(APPLE)
    set_target_properties(PhTestVst3 PROPERTIES SUFFIX "")
endif()

add_executable(PhantomVST3Test
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomVST3Test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhVst3Format.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhVst3Host.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhVst3Ids.cpp
)

target_include_directories(PhantomVST3Test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
target_compile_definitions(PhantomVST3Test PRIVATE PH_TEST_VST3_DIR="${vst3_dir}")

target_link_libraries(PhantomVST3Test PRIVATE PhEngine GTest::gtest GTest::gtest_main
    vst3::pluginterfaces)

set_target_properties(PhantomVST3Test PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module (a
# Windows plugin exports nothing).
add_dependencies(PhantomVST3Test PhantomVST3 PhTestVst3)

ph_gtest_discover_tests(PhantomVST3Test)
