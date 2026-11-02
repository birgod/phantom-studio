add_executable(PhantomPinocchioTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomPinocchioTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPinocchioKinematics.cpp
)

target_include_directories(PhantomPinocchioTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomPinocchioTest PRIVATE PhEngine pinocchio::pinocchio GTest::gtest GTest::gtest_main)

set_target_properties(PhantomPinocchioTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the plugin's sources rather than linking the module (a
# Windows plugin exports nothing).
add_dependencies(PhantomPinocchioTest PhantomPinocchio)

ph_gtest_discover_tests(PhantomPinocchioTest)
