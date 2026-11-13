add_executable(PhantomKimodoTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomKimodoTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhKimodoSkeleton.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhKimodoRuntime.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhKimodoMotionResource.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhKimodoDownload.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhKimodoSha256.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhKimodoPerformance.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhKimodoSettings.cpp)

# The plugin module exports nothing on Windows, so the test compiles the
# sources it tests rather than linking the module.
target_include_directories(PhantomKimodoTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
)

target_link_libraries(PhantomKimodoTest PRIVATE
    PhEngine
    kimodo-cpp::kimodo-cpp
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhantomKimodoTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

add_dependencies(PhantomKimodoTest PhantomKimodo)

ph_gtest_discover_tests(PhantomKimodoTest)
