add_executable(PhantomRealsenseTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomRealsenseTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhRealsenseDeviceResource.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhRealsenseRegistration.cpp
)

target_include_directories(PhantomRealsenseTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomRealsenseTest PRIVATE
    PhEngine
    librealsense::librealsense
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhantomRealsenseTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the provider's sources rather than linking the module, so
# without this it could pass against code the shipped module does not contain.
add_dependencies(PhantomRealsenseTest PhantomRealsense)

# One camera, one pipeline: two of these at once fight over the device. With
# no camera attached every test skips.
ph_gtest_discover_tests(PhantomRealsenseTest PROPERTIES RUN_SERIAL TRUE)
