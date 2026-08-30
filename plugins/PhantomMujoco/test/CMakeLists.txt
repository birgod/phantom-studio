add_executable(PhantomMujocoTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomMujocoTest.cpp
)

target_include_directories(PhantomMujocoTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
)

target_link_libraries(PhantomMujocoTest PRIVATE
    PhantomMujoco
    PhEngine
    mujoco::mujoco
    GTest::gtest
    GTest::gtest_main
)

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
)

target_include_directories(PhantomMujocoRenderTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
)

target_link_libraries(PhantomMujocoRenderTest PRIVATE
    PhantomMujoco
    PhEngine
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhantomMujocoRenderTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhantomMujocoRenderTest PROPERTIES RUN_SERIAL TRUE)
