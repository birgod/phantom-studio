# The project class itself, for what is built and loaded without a domain.
add_executable(PhantomGoTest ${CMAKE_CURRENT_SOURCE_DIR}/PhantomGoTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomGoEngineTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomGoPackagesTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomGoRuntimeTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhGoProject.cpp)
target_include_directories(PhantomGoTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
add_dependencies(PhantomGoTest PhantomGo)
# The other runtime of the coexistence test, when this build has it.
if(TARGET PhantomDotNet)
    add_dependencies(PhantomGoTest PhantomDotNet)
endif()
target_compile_definitions(PhantomGoTest PRIVATE
    PH_GO="${GO_EXECUTABLE}"
    PH_GO_RUNTIME_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../go")

target_link_libraries(PhantomGoTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhantomGoTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhantomGoTest)
