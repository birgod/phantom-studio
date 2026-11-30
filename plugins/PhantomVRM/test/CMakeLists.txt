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

# The springs swayed by Jolt, where Jolt is built.
if(TARGET PhantomJolt)
    add_executable(PhantomVRMJoltTest
        ${CMAKE_CURRENT_SOURCE_DIR}/PhantomVRMJoltTest.cpp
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
    target_include_directories(PhantomVRMJoltTest PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../src
        ${CMAKE_SOURCE_DIR}/plugins/PhantomJolt/src
        ${CMAKE_SOURCE_DIR}/engine/test)
    # PhantomJolt's alignment define does not match the shared precompiled
    # header.
    set_target_properties(PhantomVRMJoltTest PROPERTIES PH_NO_SHARED_PCH ON)
    target_link_libraries(PhantomVRMJoltTest PRIVATE
        PhantomJolt PhEngine GTest::gtest GTest::gtest_main)
    set_target_properties(PhantomVRMJoltTest PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
        RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
        PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    )
    add_dependencies(PhantomVRMJoltTest PhantomVRM)
    ph_gtest_discover_tests(PhantomVRMJoltTest)
endif()
