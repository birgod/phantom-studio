add_executable(PhantomOusterTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomOusterTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhOusterLidarResource.cpp
)

target_include_directories(PhantomOusterTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_compile_definitions(PhantomOusterTest PRIVATE
    PH_OUSTER_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/data"
    ${PH_OUSTER_DEFINITIONS})

# Not linking the plugin, it does not inherit the plugin's opt-out from the
# shared precompiled header (M_PI on MSVC).
if(MSVC)
    set_target_properties(PhantomOusterTest PROPERTIES PH_NO_SHARED_PCH ON)
endif()

target_link_libraries(PhantomOusterTest PRIVATE
    PhEngine
    OusterSDK::ouster_sensor
    OusterSDK::ouster_pcap
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhantomOusterTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# As the module does: the SDK's static libraries carry their own spdlog, and
# an executable exports what a shared library it loads refers to -- left
# visible, the SDK's copy answers the engine's calls into spdlog.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_options(PhantomOusterTest PRIVATE "LINKER:--exclude-libs,ALL")
endif()

# The test compiles the module's sources rather than linking the module, so
# without this it could pass against code the shipped module does not contain.
add_dependencies(PhantomOusterTest PhantomOuster)

# The network test listens on fixed ports.
ph_gtest_discover_tests(PhantomOusterTest PROPERTIES RUN_SERIAL TRUE)
