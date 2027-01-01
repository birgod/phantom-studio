# The plugin's sources too: a plugin module on Windows exports nothing but its
# entry point. Linking the module below still brings its usage requirements
# (the alignment define, the SSE4.2 flag) and builds it first.
file(GLOB PH_JOLT_PLUGIN_SOURCES CONFIGURE_DEPENDS
     ${CMAKE_CURRENT_SOURCE_DIR}/../src/*.cpp)

add_executable(PhantomJoltTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomJoltTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomJoltSoftBodyTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomJoltBreakTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomJoltJointTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomJoltRagdollTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomJoltFloatTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomJoltCacheTest.cpp
    ${PH_JOLT_PLUGIN_SOURCES}
)

target_include_directories(PhantomJoltTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
    ${CMAKE_SOURCE_DIR}/engine/test/scene
)

# Jolt's -mavx2 does not match the shared precompiled header.
set_target_properties(PhantomJoltTest PROPERTIES PH_NO_SHARED_PCH ON)

target_link_libraries(PhantomJoltTest PRIVATE
    PhantomJolt
    PhEngine
    Jolt::Jolt
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhantomJoltTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhantomJoltTest)
