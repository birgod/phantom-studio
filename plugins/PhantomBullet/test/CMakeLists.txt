add_executable(PhantomBulletTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomBulletTest.cpp
)

target_include_directories(PhantomBulletTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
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
