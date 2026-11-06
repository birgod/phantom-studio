cmake_minimum_required(VERSION 3.16)

project(PhantomAzureKinect CXX)

ph_plugin_begin(AzureKinect)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(azure-kinect-sensor-sdk REQUIRED CONFIG)

# The SDK's libraries are vendored beside the module like any linked dependency.
# The depth engine is not linked: k4a opens it by name once a camera starts.
if(WIN32)
    # It looks beside its own DLL.
    ph_add_plugin(AzureKinect
        LINK azure-kinect-sensor-sdk::azure-kinect-sensor-sdk
        RUNTIME_DIRS "${AZURE_KINECT_RUNTIME_DIR}"
        RUNTIME_FILES "${AZURE_KINECT_DEPTH_ENGINE}")
else()
    # Its runpath is $ORIGIN/libk4a1.4, and that is the one place it looks. After
    # the bundle step, which only clears files: the directory stays and is
    # refreshed.
    ph_add_plugin(AzureKinect
        LINK azure-kinect-sensor-sdk::azure-kinect-sensor-sdk
        RUNTIME_DIRS "${AZURE_KINECT_RUNTIME_DIR}")
    add_custom_command(TARGET PhantomAzureKinect POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory
            "$<TARGET_FILE_DIR:PhantomAzureKinect>/libk4a1.4"
        COMMAND ${CMAKE_COMMAND} -E copy
            "${AZURE_KINECT_DEPTH_ENGINE}"
            "$<TARGET_FILE_DIR:PhantomAzureKinect>/libk4a1.4/"
        COMMENT "Bundling the Azure Kinect depth engine"
        VERBATIM)
endif()

# Linux: without these udev rules only root can open the camera.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_custom_command(TARGET PhantomAzureKinect POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy
            "${CMAKE_CURRENT_SOURCE_DIR}/udev/99-k4a.rules"
            "${PH_PLUGIN_DIR}/AzureKinect/resources/99-k4a.rules"
        VERBATIM)
endif()
