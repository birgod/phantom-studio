file(GLOB PH_TORCH_PLUGIN_SOURCES CONFIGURE_DEPENDS
     ${CMAKE_CURRENT_SOURCE_DIR}/../src/*.cpp)

# The plugin's sources rather than its module: a plugin module on Windows
# exports nothing to link against.
add_executable(PhantomTorchTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomTorchTest.cpp
    ${PH_TORCH_PLUGIN_SOURCES}
)

target_include_directories(PhantomTorchTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
)

target_link_libraries(PhantomTorchTest PRIVATE
    PhEngine
    Torch::Torch
    GTest::gtest
    GTest::gtest_main
)

# Which libtorch it runs against, as the package itself says.
target_compile_definitions(PhantomTorchTest PRIVATE
    PH_TEST_TORCH_DEVICE="${TORCH_DEVICE}")

# Built with it, so the test cannot pass against code the module does not
# contain.
add_dependencies(PhantomTorchTest PhantomTorch)

set_target_properties(PhantomTorchTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# Windows looks beside the executable, and libtorch's imported targets name no
# DLLs to copy there: the module has them beside it, the test does not.
if(WIN32)
    file(GLOB PH_TORCH_DLLS "${TORCH_LIBRARY_DIR}/*.dll")
    if(PH_TORCH_DLLS)
        add_custom_command(TARGET PhantomTorchTest POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${PH_TORCH_DLLS} "$<TARGET_FILE_DIR:PhantomTorchTest>"
            VERBATIM)
    endif()
endif()

# The CUDA the bundle carries, from where it is installed: gigabytes to copy,
# and CUPTI is not on PATH. A launcher, as the test has to start to be listed,
# which no property of the tests reaches.
if(PH_TORCH_CUDA_DIRS)
    set(PH_TORCH_LAUNCHER "${CMAKE_COMMAND}" -E env)
    foreach(DIR ${PH_TORCH_CUDA_DIRS})
        file(TO_NATIVE_PATH "${DIR}" DIR)
        list(APPEND PH_TORCH_LAUNCHER --modify "PATH=path_list_prepend:${DIR}")
    endforeach()
    set_target_properties(PhantomTorchTest PROPERTIES
        TEST_LAUNCHER "${PH_TORCH_LAUNCHER};--")
endif()

# Listing them maps two gigabytes of CUDA, which takes its time once.
ph_gtest_discover_tests(PhantomTorchTest DISCOVERY_TIMEOUT 60)
