add_executable(PhantomFTDITest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomFtdiTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhFtdiDeviceTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhFtdi.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhFtdiIo.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhFtdiDevice.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhFtdiProvider.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhFtdiHeaderResource.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhFtdiSettings.cpp
)

target_include_directories(PhantomFTDITest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomFTDITest PRIVATE
    PhEngine
    libftdi::libftdi
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhantomFTDITest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# ⚠️ The test compiles the plugin's sources rather than linking the module, so
# without this it can pass against code the shipped .so does not contain.
add_dependencies(PhantomFTDITest PhantomFTDI)

# One USB device, one claim: two of these at once fight over the interface.
ph_gtest_discover_tests(PhantomFTDITest PROPERTIES RUN_SERIAL TRUE)
