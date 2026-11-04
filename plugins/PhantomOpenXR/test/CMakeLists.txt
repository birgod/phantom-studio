# A runtime of our own, reached by the loader like any other, and what the tests
# look through.
add_library(PhFakeXrRuntime MODULE
    ${CMAKE_CURRENT_SOURCE_DIR}/PhFakeXrRuntime.cpp
)
target_link_libraries(PhFakeXrRuntime PRIVATE
    openxr-loader::openxr-loader Vulkan::Headers)
target_compile_definitions(PhFakeXrRuntime PRIVATE XR_EXTENSION_PROTOTYPES)
set_target_properties(PhFakeXrRuntime PROPERTIES
    PREFIX "lib"
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

add_executable(PhantomOpenXRTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomOpenXRTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhOpenXrDeviceResource.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhOpenXrViewComponent3d.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhXrVulkan.cpp
)
target_include_directories(PhantomOpenXRTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(PhantomOpenXRTest PRIVATE
    PhEngine GTest::gtest GTest::gtest_main
    openxr-loader::openxr-loader Vulkan::Headers ${CMAKE_DL_LIBS})
target_compile_definitions(PhantomOpenXRTest PRIVATE
    PH_FAKE_XR_RUNTIME="$<TARGET_FILE:PhFakeXrRuntime>")
set_target_properties(PhantomOpenXRTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
add_dependencies(PhantomOpenXRTest PhantomOpenXR PhFakeXrRuntime)

ph_gtest_discover_tests(PhantomOpenXRTest)
