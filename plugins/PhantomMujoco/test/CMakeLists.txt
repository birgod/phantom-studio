# MuJoCo's own model tree, vendored unmodified from the release this plugin
# links. Every test reads its models from here.
set(PH_MUJOCO_MODEL_DIR "${CMAKE_CURRENT_SOURCE_DIR}/data/model")

file(GLOB PH_MUJOCO_PLUGIN_SOURCES CONFIGURE_DEPENDS
     ${CMAKE_CURRENT_SOURCE_DIR}/../src/*.cpp)

# The plugin's sources rather than its module: a plugin module on Windows
# exports nothing to link against.
add_executable(PhantomMujocoTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomMujocoForceTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomMujocoGroundTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomMujocoImportTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomMujocoModelTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomMujocoSoftBodyTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomMujocoBreakTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomMujocoJointTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomMujocoRagdollTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomMujocoFloatTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomMujocoWorldTest.cpp
    ${PH_MUJOCO_PLUGIN_SOURCES}
)

target_compile_definitions(PhantomMujocoTest PRIVATE
    PH_MUJOCO_MODEL_DIR="${PH_MUJOCO_MODEL_DIR}"
)

target_include_directories(PhantomMujocoTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
    ${CMAKE_SOURCE_DIR}/engine/test/scene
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

# The other backends, compared against: their sources and what their modules
# link, as for this plugin's own -- a plugin module on Windows exports nothing
# to link against. Linking the module still brings its usage requirements
# (Jolt's alignment define and SSE4.2 flag). The packages are GLOBAL in their
# plugins so their targets resolve here.
foreach(PH_BACKEND Bullet Jolt)
    if(NOT TARGET Phantom${PH_BACKEND})
        continue()
    endif()
    set(PH_BACKEND_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../Phantom${PH_BACKEND})
    file(GLOB PH_BACKEND_SOURCES CONFIGURE_DEPENDS ${PH_BACKEND_DIR}/src/*.cpp)
    # Not the plugin class: its header defines the module's entry points
    # (PH_REGISTER_PLUGIN), which this plugin's own sources define already.
    list(FILTER PH_BACKEND_SOURCES EXCLUDE REGEX "Plugin\\.cpp$")
    target_sources(PhantomMujocoTest PRIVATE ${PH_BACKEND_SOURCES})
    target_include_directories(PhantomMujocoTest PRIVATE ${PH_BACKEND_DIR}/src)
    target_link_libraries(PhantomMujocoTest PRIVATE
        Phantom${PH_BACKEND}
        $<TARGET_PROPERTY:Phantom${PH_BACKEND},LINK_LIBRARIES>)
    string(TOUPPER ${PH_BACKEND} PH_BACKEND_UPPER)
    target_compile_definitions(PhantomMujocoTest PRIVATE
        PH_TEST_${PH_BACKEND_UPPER}=1)
endforeach()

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
