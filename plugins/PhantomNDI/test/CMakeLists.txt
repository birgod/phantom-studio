add_executable(PhantomNDITest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomNDITest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhNdiOutputTarget.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhNdiReceiver.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhNdiSources.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhNdiRuntime.cpp
)

target_include_directories(PhantomNDITest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
    ${NDI_INCLUDE_DIR}
)

target_link_libraries(PhantomNDITest PRIVATE
    PhEngine
    ${NDI_LIBRARY}
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhantomNDITest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Linked through its import library by path, so TARGET_RUNTIME_DLLS does not
# know the DLL: without it beside the test, listing the tests fails.
if(WIN32)
    ph_copy_after_build(PhantomNDITest "${PH_BIN_DIR}" "${NDI_RUNTIME_DIR}/${NDI_LIBS}.dll")
endif()

# Opens a real sender and a real finder; two at once confuse each other.
ph_gtest_discover_tests(PhantomNDITest PROPERTIES RUN_SERIAL TRUE)
