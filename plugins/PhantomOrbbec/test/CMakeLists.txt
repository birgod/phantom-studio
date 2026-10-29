add_executable(PhantomOrbbecTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomOrbbecTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhOrbbecDeviceResource.cpp
)

target_include_directories(PhantomOrbbecTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomOrbbecTest PRIVATE
    PhEngine
    orbbecsdk::orbbecsdk
    GTest::gtest
    GTest::gtest_main
)

if(WIN32)
    target_compile_definitions(PhantomOrbbecTest PRIVATE NOMINMAX)
endif()

set_target_properties(PhantomOrbbecTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# The test compiles the module's sources rather than linking the module, so
# without this it could pass against code the shipped module does not contain.
add_dependencies(PhantomOrbbecTest PhantomOrbbec)

# One camera, one pipeline: two of these at once fight over the device.
ph_gtest_discover_tests(PhantomOrbbecTest PROPERTIES RUN_SERIAL TRUE)
