# A Go library for the test to load, many times over.
if(WIN32)
    set(LIBRARY_EXTENSION dll)
elseif(APPLE)
    set(LIBRARY_EXTENSION dylib)
else()
    set(LIBRARY_EXTENSION so)
endif()
set(LIBRARY "${CMAKE_CURRENT_BINARY_DIR}/phantomgotest.${LIBRARY_EXTENSION}")
add_custom_command(OUTPUT "${LIBRARY}"
    COMMAND ${CMAKE_COMMAND} -E env CGO_ENABLED=1 GOWORK=off
        "${GO_EXECUTABLE}" build -buildmode=c-shared -o "${LIBRARY}" .
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/library"
    DEPENDS library/go.mod library/main.go
    COMMENT "Building the Go library PhantomGoTest loads"
    VERBATIM)
add_custom_target(PhantomGoTestLibrary DEPENDS "${LIBRARY}")

add_executable(PhantomGoTest ${CMAKE_CURRENT_SOURCE_DIR}/PhantomGoTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhGoLibrary.cpp)
target_include_directories(PhantomGoTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
add_dependencies(PhantomGoTest PhantomGo PhantomGoTestLibrary)
# The other runtime of the coexistence test, when this build has it.
if(TARGET PhantomDotNet)
    add_dependencies(PhantomGoTest PhantomDotNet)
endif()
target_compile_definitions(PhantomGoTest PRIVATE PH_GO_TEST_LIBRARY="${LIBRARY}")

target_link_libraries(PhantomGoTest PRIVATE PhEngine GTest::gtest GTest::gtest_main)

set_target_properties(PhantomGoTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

ph_gtest_discover_tests(PhantomGoTest)
