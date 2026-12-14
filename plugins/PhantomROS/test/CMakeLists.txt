file(GLOB PH_ROS_PLUGIN_SOURCES CONFIGURE_DEPENDS
     ${CMAKE_CURRENT_SOURCE_DIR}/../src/*.cpp)

add_executable(PhantomROSTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomROSEncodeTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomROSUrdfTest.cpp
    ${PH_ROS_PLUGIN_SOURCES}
)

target_include_directories(PhantomROSTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
    ${CMAKE_CURRENT_SOURCE_DIR}/../bridge)

target_link_libraries(PhantomROSTest PRIVATE
    PhEngine
    pugixml::pugixml
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhantomROSTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module, so
# without this it could pass against code the shipped module does not contain.
add_dependencies(PhantomROSTest PhantomROS)

# Without ROS only the URDF and message tests are built: the rest need its message headers
# and its bridge.
if(TARGET PhantomROSBridge)
    target_sources(PhantomROSTest PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/PhantomROSTest.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../bridge/PhRosConvert.cpp)

    # The message headers only: the conversions read message structs, which are
    # header-only, so the test imports nothing from ROS and lists its tests on a
    # machine without it. ROS itself it reaches the way the plugin does, by
    # mapping the built bridge.
    target_link_libraries(PhantomROSTest PRIVATE ${sensor_msgs_TARGETS}
                                                 ${nav_msgs_TARGETS})
    # The bridge's conversions bring the messages' templates, past MSVC's
    # default count of sections in one object.
    if(MSVC)
        target_compile_options(PhantomROSTest PRIVATE /bigobj)
    endif()
    # The targets name ROS's libraries (their Python bindings too); with only
    # their headers used, none is kept.
    if(UNIX AND NOT APPLE)
        target_link_options(PhantomROSTest PRIVATE "LINKER:--as-needed")
    endif()

    target_compile_definitions(PhantomROSTest PRIVATE
        PH_ROS_BUILD_ROOT="${PH_ROS_ROOT_CMAKE}"
        PH_ROS_TEST_BRIDGE_DIR="$<TARGET_FILE_DIR:PhantomROSBridge>")

    add_dependencies(PhantomROSTest PhantomROSBridge)
endif()

# ⚠️ An installation without an rpath (apt's /opt/ros) finds its own libraries
# and what it maps later (the middleware, the typesupports) only through
# LD_LIBRARY_PATH as the process starts, as a sourced shell has it.
set(_ph_ros_test_environment)
if(TARGET PhantomROSBridge AND UNIX AND NOT APPLE)
    set(_ph_ros_library_path "${PH_ROS_ROOT_CMAKE}/lib")
    foreach(_ph_vendored ${_ph_ros_vendored})
        if(IS_DIRECTORY "${_ph_vendored}/lib")
            string(APPEND _ph_ros_library_path ":${_ph_vendored}/lib")
        endif()
    endforeach()
    set(_ph_ros_test_environment ENVIRONMENT_MODIFICATION
        "LD_LIBRARY_PATH=path_list_prepend:${_ph_ros_library_path}")
endif()

# One ROS per process, and the in-process nodes share a domain: serial.
ph_gtest_discover_tests(PhantomROSTest PROPERTIES RUN_SERIAL TRUE
    ${_ph_ros_test_environment})
