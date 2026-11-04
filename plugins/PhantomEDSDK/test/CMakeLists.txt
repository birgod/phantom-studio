# The module's sources against a fake of the SDK's C API, compiled with the real
# headers, on every machine. See ../CMakeLists.txt.
add_executable(PhantomEDSDKTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomEDSDKTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhFakeEdsdk.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhEdsdkCamera.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhEdsdkHost.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhEdsdkValues.cpp
)

target_include_directories(PhantomEDSDKTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomEDSDKTest PRIVATE
    PhEngine
    PhEdsdkHeaders
    GTest::gtest
    GTest::gtest_main
)

if(WIN32)
    target_link_libraries(PhantomEDSDKTest PRIVATE ole32 user32)
    target_compile_definitions(PhantomEDSDKTest PRIVATE NOMINMAX BUILD_EDSDK_DLL)
endif()

set_target_properties(PhantomEDSDKTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhantomEDSDKTest PROPERTIES RUN_SERIAL TRUE)
