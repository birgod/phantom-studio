add_executable(PhantomAJANTV2Test
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomAJANTV2Test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhAjaApi.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhAjaCapture.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhAjaCaptures.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhAjaVideoConverter.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhAjaOutputTarget.cpp)

target_include_directories(PhantomAJANTV2Test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src)

target_link_libraries(PhantomAJANTV2Test PRIVATE
    PhEngine
    AJA::ajantv2
    libyuv::libyuv
    GTest::gtest
    GTest::gtest_main)

if(WIN32)
    target_compile_definitions(PhantomAJANTV2Test PRIVATE NOMINMAX)
endif()

set_target_properties(PhantomAJANTV2Test PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}")

ph_gtest_discover_tests(PhantomAJANTV2Test PROPERTIES RUN_SERIAL TRUE)
