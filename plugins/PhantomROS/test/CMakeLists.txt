file(GLOB PH_ROS_PLUGIN_SOURCES CONFIGURE_DEPENDS
     ${CMAKE_CURRENT_SOURCE_DIR}/../src/*.cpp)

add_executable(PhantomROSTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomROSTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomROSUrdfTest.cpp
    ${PH_ROS_PLUGIN_SOURCES}
    ${CMAKE_CURRENT_SOURCE_DIR}/../bridge/PhRosConvert.cpp
)

target_include_directories(PhantomROSTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
    ${CMAKE_CURRENT_SOURCE_DIR}/../bridge)

# The message headers only: the conversions read message structs, which are
# header-only, so the test imports nothing from ROS and lists its tests on a
# machine without it. ROS itself it reaches the way the plugin does, by
# mapping the built bridge.
target_link_libraries(PhantomROSTest PRIVATE
    PhEngine
    ${sensor_msgs_TARGETS}
    GTest::gtest
    GTest::gtest_main
)

target_compile_definitions(PhantomROSTest PRIVATE
    PH_ROS_BUILD_ROOT="${PH_ROS_ROOT_CMAKE}"
    PH_ROS_TEST_BRIDGE_DIR="$<TARGET_FILE_DIR:PhantomROSBridge>")

set_target_properties(PhantomROSTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module, so
# without this it could pass against code the shipped module does not contain.
add_dependencies(PhantomROSTest PhantomROS PhantomROSBridge)

# One ROS per process, and the in-process nodes share a domain: serial.
ph_gtest_discover_tests(PhantomROSTest PROPERTIES RUN_SERIAL TRUE)
