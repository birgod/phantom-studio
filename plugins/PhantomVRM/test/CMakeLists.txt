add_executable(PhantomVRMTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomVRMTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhVrmComponent3d.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhVrmContainer3dResource.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhVrmExpressionsComponent3d.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhVrmFace.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhVrmLookAtComponent3d.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhVrmModel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhVrmMToonMaterial3dResource.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhVrmSpring.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhVrmSpringBoneComponent3d.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhVrmSpringPhysics.cpp
)

target_include_directories(PhantomVRMTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomVRMTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhantomVRMTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module (a
# Windows plugin exports nothing).
add_dependencies(PhantomVRMTest PhantomVRM)

ph_gtest_discover_tests(PhantomVRMTest)

# The springs swayed by each physics backend that is built.
function(ph_vrm_physics_test BACKEND PLUGIN PROVIDER)
    if(NOT TARGET ${PLUGIN})
        return()
    endif()
    set(NAME ${PLUGIN}VRMTest)
    add_executable(${NAME}
        ${CMAKE_CURRENT_SOURCE_DIR}/PhantomVRMPhysicsTest.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhVrmComponent3d.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhVrmContainer3dResource.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhVrmExpressionsComponent3d.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhVrmFace.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhVrmLookAtComponent3d.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhVrmModel.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhVrmMToonMaterial3dResource.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhVrmSpring.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhVrmSpringBoneComponent3d.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhVrmSpringPhysics.cpp
    )
    target_compile_definitions(${NAME} PRIVATE
        PH_VRM_BACKEND="${BACKEND}"
        PH_VRM_PROVIDER=${PROVIDER}
        PH_VRM_PROVIDER_HEADER="${PROVIDER}.hpp")
    target_include_directories(${NAME} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../src
        ${CMAKE_SOURCE_DIR}/plugins/${PLUGIN}/src
        ${CMAKE_SOURCE_DIR}/engine/test)
    # A backend's flags (Jolt's alignment define) may not match the shared
    # precompiled header.
    set_target_properties(${NAME} PROPERTIES PH_NO_SHARED_PCH ON)
    # The backend's sources too, with what its module links: a plugin module
    # on Windows exports nothing to link against. Linking the module itself
    # still brings its usage requirements (Jolt's defines and flags).
    file(GLOB _ph_backend_sources CONFIGURE_DEPENDS
         ${CMAKE_SOURCE_DIR}/plugins/${PLUGIN}/src/*.cpp)
    target_sources(${NAME} PRIVATE ${_ph_backend_sources})
    target_link_libraries(${NAME} PRIVATE
        ${PLUGIN} $<TARGET_PROPERTY:${PLUGIN},LINK_LIBRARIES>
        PhEngine GTest::gtest GTest::gtest_main)
    # With the backend's linker too: lld refuses libmujoco, so MuJoCo's module
    # links with the GNU one.
    get_target_property(_ph_backend_linker ${PLUGIN} LINKER_TYPE)
    if(_ph_backend_linker)
        set_target_properties(${NAME} PROPERTIES LINKER_TYPE ${_ph_backend_linker})
    endif()
    set_target_properties(${NAME} PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
        RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
        PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    )
    add_dependencies(${NAME} PhantomVRM)
    ph_gtest_discover_tests(${NAME})
endfunction()

ph_vrm_physics_test(jolt PhantomJolt PhJoltProvider)
ph_vrm_physics_test(bullet PhantomBullet PhBulletProvider)
ph_vrm_physics_test(mujoco PhantomMujoco PhMujocoProvider)

# MToon as the engine makes it with the plugin loaded, drawn.
add_executable(PhantomVRMRenderTest ${CMAKE_CURRENT_SOURCE_DIR}/PhantomVRMRenderTest.cpp)

target_include_directories(PhantomVRMRenderTest PRIVATE ${CMAKE_SOURCE_DIR}/engine/test/gpu)

target_link_libraries(PhantomVRMRenderTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhantomVRMRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

add_dependencies(PhantomVRMRenderTest PhantomVRM)

ph_gtest_discover_tests(PhantomVRMRenderTest PROPERTIES RESOURCE_LOCK gpu)
