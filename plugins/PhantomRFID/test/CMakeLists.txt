add_executable(PhantomRFIDTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomRfidTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhMfrc522Test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhRdm6300Test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhPn532Test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhKeyboardWedgeTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhLogicalAccessTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhIso14443a.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhMfrc522.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhMfrc522Reader.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhRdm6300.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPn532.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhKeyboardWedge.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPort100.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhPort100Reader.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhRfidChipProvider.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhRfidChipDevices.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhLogicalAccessProvider.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhLogicalAccessReader.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhLogicalAccessReaderResource.cpp
)

target_include_directories(PhantomRFIDTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src)

# Where the CMakeLists copied LLA's dlopen-ed backends. The test asserts that
# this is where LLA actually finds them.
target_compile_definitions(PhantomRFIDTest PRIVATE
    PH_LLA_BACKEND_DIR="${PH_LLA_BACKEND_DIR}")

target_link_libraries(PhantomRFIDTest PRIVATE
    PhEngine
    libusb::libusb
    logicalaccess::core
    logicalaccess::mifarecards
    logicalaccess::mifareultralightcards
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhantomRFIDTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# ⚠️ The test compiles the plugin's sources rather than linking the module, so
# without this the test can pass against code the shipped .so does not contain
# -- which is exactly what happened: Type B sensing was added, the test proved
# it, and the editor kept loading a module built before it existed. The bundled
# LLA backends also have to be in place before the first test runs.
add_dependencies(PhantomRFIDTest PhantomRFID)

# One USB device, one claim: two of these at once fight over the interface.
ph_gtest_discover_tests(PhantomRFIDTest PROPERTIES RUN_SERIAL TRUE)
