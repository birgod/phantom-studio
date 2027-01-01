# The plugin's sources too: a plugin module on Windows exports nothing but its
# entry point. Linking the module below still builds it first.
file(GLOB PH_BULLET_PLUGIN_SOURCES CONFIGURE_DEPENDS
     ${CMAKE_CURRENT_SOURCE_DIR}/../src/*.cpp)

add_executable(PhantomBulletTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomBulletTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomBulletSoftBodyTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomBulletBreakTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomBulletJointTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomBulletRagdollTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomBulletFloatTest.cpp
    ${PH_BULLET_PLUGIN_SOURCES}
)

target_include_directories(PhantomBulletTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
    ${CMAKE_SOURCE_DIR}/engine/test/scene
)

target_link_libraries(PhantomBulletTest PRIVATE
    PhantomBullet
    PhEngine
    Bullet::Bullet
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhantomBulletTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhantomBulletTest)
