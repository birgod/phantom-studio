add_executable(PhantomLaserTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhIldaTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhLaserDeviceTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhLaserMiddleTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhLaserPlanTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhEtherDream.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhIdn.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhIlda.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhIldaPlayerNode.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhIldaResource.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhLaserLines.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhLaserLink.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhLaserMiddle.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhLaserMirrors.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhLaserNodes.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhLaserOutputResource.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhLaserPlan.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhLaserSafety.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhLaserStream.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhLaserWall.cpp
)

target_include_directories(PhantomLaserTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomLaserTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhantomLaserTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module (a
# Windows plugin exports nothing).
add_dependencies(PhantomLaserTest PhantomLaser)

ph_gtest_discover_tests(PhantomLaserTest)
