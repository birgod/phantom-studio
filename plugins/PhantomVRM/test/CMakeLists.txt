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
