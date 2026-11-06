add_executable(PhantomAzureKinectTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomAzureKinectTest.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhAzureKinectConvert.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/PhAzureKinectDeviceResource.cpp
)

target_include_directories(PhantomAzureKinectTest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src)

# A device's calibration, from the SDK's own tests (MIT), its lens model changed
# to the one retail cameras have, whose centre of distortion is zero.
target_compile_definitions(PhantomAzureKinectTest PRIVATE
    PH_AZURE_KINECT_TEST_CALIBRATION="${CMAKE_CURRENT_SOURCE_DIR}/calibration.json")

target_link_libraries(PhantomAzureKinectTest PRIVATE
    PhEngine
    azure-kinect-sensor-sdk::azure-kinect-sensor-sdk
    GTest::gtest
    GTest::gtest_main
)

set_target_properties(PhantomAzureKinectTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)

# On Linux the build's rpath reaches the SDK in its package. Windows looks beside
# the executable; k4a looks for the depth engine beside itself.
if(WIN32)
    add_custom_command(TARGET PhantomAzureKinectTest POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${AZURE_KINECT_RUNTIME_DIR}/k4a.dll"
            "${AZURE_KINECT_RUNTIME_DIR}/k4arecord.dll"
            "${AZURE_KINECT_DEPTH_ENGINE}"
            "$<TARGET_FILE_DIR:PhantomAzureKinectTest>"
        VERBATIM)
endif()

# The test compiles the module's sources rather than linking the module, so
# without this it could pass against code the shipped module does not contain.
add_dependencies(PhantomAzureKinectTest PhantomAzureKinect)

# One camera, one driver: two of these at once fight over the device.
ph_gtest_discover_tests(PhantomAzureKinectTest PROPERTIES RUN_SERIAL TRUE)

# The bundle as it ships, with none of the plugin's sources compiled in.
add_executable(PhantomAzureKinectBundleTest
    ${CMAKE_CURRENT_SOURCE_DIR}/PhantomAzureKinectBundleTest.cpp)
target_compile_definitions(PhantomAzureKinectBundleTest PRIVATE
    PH_AZURE_KINECT_BUNDLE="${PH_PLUGIN_DIR}/AzureKinect")
target_link_libraries(PhantomAzureKinectBundleTest PRIVATE
    PhEngine
    GTest::gtest
    GTest::gtest_main
)
set_target_properties(PhantomAzureKinectBundleTest PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
    PDB_OUTPUT_DIRECTORY "${PH_BIN_DIR}"
)
add_dependencies(PhantomAzureKinectBundleTest PhantomAzureKinect)
ph_gtest_discover_tests(PhantomAzureKinectBundleTest PROPERTIES RUN_SERIAL TRUE)
