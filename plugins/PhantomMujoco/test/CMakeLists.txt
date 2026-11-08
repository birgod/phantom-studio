# MuJoCo's own model tree, vendored unmodified from the release this plugin
# links. Every test reads its models from here.
set(PH_MUJOCO_MODEL_DIR "${CMAKE_CURRENT_SOURCE_DIR}/data/model")

file(GLOB PH_MUJOCO_PLUGIN_SOURCES CONFIGURE_DEPENDS
     ${CMAKE_CURRENT_SOURCE_DIR}/../src/*.cpp)

# The plugin's sources rather than its module: a plugin module on Windows
# exports nothing to link against.
add_executable(PhantomMujocoTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomMujocoImportTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomMujocoModelTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomMujocoWorldTest.cpp
    ${PH_MUJOCO_PLUGIN_SOURCES}
)

target_compile_definitions(PhantomMujocoTest PRIVATE
    PH_MUJOCO_MODEL_DIR="${PH_MUJOCO_MODEL_DIR}"
)

target_include_directories(PhantomMujocoTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
)

target_link_libraries(PhantomMujocoTest PRIVATE
    PhEngine
    mujoco::mujoco
    pugixml::pugixml
    GTest::gtest
    GTest::gtest_main
)

# Built with it, so the test cannot pass against code the module does not
# contain.
add_dependencies(PhantomMujocoTest PhantomMujoco)

if(TARGET PhantomBullet)
    target_include_directories(PhantomMujocoTest PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../PhantomBullet/src
    )
    target_link_libraries(PhantomMujocoTest PRIVATE PhantomBullet)
    target_compile_definitions(PhantomMujocoTest PRIVATE PH_TEST_BULLET=1)
endif()

if(TARGET PhantomJolt)
    target_include_directories(PhantomMujocoTest PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../PhantomJolt/src
    )
    target_link_libraries(PhantomMujocoTest PRIVATE PhantomJolt)
    target_compile_definitions(PhantomMujocoTest PRIVATE PH_TEST_JOLT=1)
endif()

set_target_properties(PhantomMujocoTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhantomMujocoTest)

add_executable(PhantomMujocoRenderTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomMujocoRenderTest.cpp
    ${PH_MUJOCO_PLUGIN_SOURCES}
)

target_compile_definitions(PhantomMujocoRenderTest PRIVATE
    PH_MUJOCO_MODEL_DIR="${PH_MUJOCO_MODEL_DIR}"
)

target_include_directories(PhantomMujocoRenderTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
)

target_link_libraries(PhantomMujocoRenderTest PRIVATE
    PhEngine
    mujoco::mujoco
    pugixml::pugixml
    GTest::gtest
    GTest::gtest_main
)

add_dependencies(PhantomMujocoRenderTest PhantomMujoco)

set_target_properties(PhantomMujocoRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhantomMujocoRenderTest PROPERTIES RUN_SERIAL TRUE)
