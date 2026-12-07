cmake_minimum_required(VERSION 3.27)

project(PhantomROS)

ph_plugin_begin(ROS)

# ROS 2 is not a conan package: it is an installation on this machine (a
# binary archive with its pixi environment on Windows, /opt/ros/<distro> on
# Linux), found the way the plugin finds it at run time: PH_ROS_ROOT, then a
# sourced environment's AMENT_PREFIX_PATH, then /opt/ros.
#
# Looked for again whenever the cache holds no installation, rather than only
# on the first configure: one that ran before ROS was installed (or before
# PH_ROS_ROOT was set) would otherwise pin the empty answer for good.
set(PH_ROS_ROOT "" CACHE PATH
    "ROS 2 installation the ROS plugin is built against (its prefix)")
if(NOT PH_ROS_ROOT OR NOT EXISTS "${PH_ROS_ROOT}/share/rclcpp")
    set(_ph_ros_candidates "$ENV{PH_ROS_ROOT}")
    if(WIN32)
        list(APPEND _ph_ros_candidates $ENV{AMENT_PREFIX_PATH})
    else()
        string(REPLACE ":" ";" _ph_ament_paths "$ENV{AMENT_PREFIX_PATH}")
        file(GLOB _ph_opt_ros LIST_DIRECTORIES true "/opt/ros/*")
        list(APPEND _ph_ros_candidates ${_ph_ament_paths} ${_ph_opt_ros})
    endif()
    foreach(_ph_prefix ${_ph_ros_candidates})
        if(_ph_prefix AND EXISTS "${_ph_prefix}/share/rclcpp")
            file(TO_CMAKE_PATH "${_ph_prefix}" _ph_prefix)
            set(PH_ROS_ROOT "${_ph_prefix}" CACHE PATH
                "ROS 2 installation the ROS plugin is built against (its prefix)"
                FORCE)
            break()
        endif()
    endforeach()
endif()

# Without one the plugin is still built, all but the bridge below: importing a
# URDF needs no ROS, and a Raspberry Pi OS has none to install.
if(NOT PH_ROS_ROOT OR NOT EXISTS "${PH_ROS_ROOT}/share/rclcpp")
    message(WARNING
        "PhantomROS: no ROS 2 installation found -- URDF robots import, ROS "
        "nodes do not run. Set PH_ROS_ROOT to its prefix (the folder holding "
        "local_setup.bat / setup.bash) to build them.")
    # URDF is XML: pugixml::pugixml is the engine's (found there, globally).
    ph_add_plugin(ROS NO_VENDOR_DEPS LINK pugixml::pugixml)
    return()
endif()
file(TO_CMAKE_PATH "${PH_ROS_ROOT}" PH_ROS_ROOT_CMAKE)

# What ROS's CMake packages expect of a sourced environment: the ament index on
# AMENT_PREFIX_PATH and ament's Python modules importable. Set for the find and
# put back after, so nothing configured later (conan above all) runs with a
# Python path pointing into ROS.
set(_ph_saved_ament "$ENV{AMENT_PREFIX_PATH}")
set(_ph_saved_pythonpath "$ENV{PYTHONPATH}")
set(ENV{AMENT_PREFIX_PATH} "${PH_ROS_ROOT_CMAKE}")
if(WIN32)
    set(_ph_ros_site "${PH_ROS_ROOT_CMAKE}/Lib/site-packages")
else()
    file(GLOB _ph_ros_site "${PH_ROS_ROOT_CMAKE}/lib/python3*/site-packages")
endif()
set(ENV{PYTHONPATH} "${_ph_ros_site}")

# The ROS prefix, the vendored packages it keeps under opt/ (console_bridge,
# found by ROS's own configs), and on Windows the pixi environment beside it
# for the third-party packages it does not vendor. Scoped to this directory.
set(_ph_ros_prefixes "${PH_ROS_ROOT_CMAKE}")
file(GLOB _ph_ros_vendored LIST_DIRECTORIES true "${PH_ROS_ROOT_CMAKE}/opt/*")
list(APPEND _ph_ros_prefixes ${_ph_ros_vendored})
if(WIN32)
    # In the installation's folder, or beside it as ROS documents the layout
    # (C:\pixi_ws\.pixi with C:\pixi_ws\ros2-windows).
    get_filename_component(_ph_ros_parent "${PH_ROS_ROOT_CMAKE}" DIRECTORY)
    if(EXISTS "${PH_ROS_ROOT_CMAKE}/.pixi/envs/default/Library")
        list(APPEND _ph_ros_prefixes
             "${PH_ROS_ROOT_CMAKE}/.pixi/envs/default/Library")
    elseif(EXISTS "${_ph_ros_parent}/.pixi/envs/default/Library")
        list(APPEND _ph_ros_prefixes "${_ph_ros_parent}/.pixi/envs/default/Library")
    elseif(DEFINED ENV{CONDA_PREFIX})
        list(APPEND _ph_ros_prefixes "$ENV{CONDA_PREFIX}/Library")
    endif()
endif()
list(APPEND CMAKE_PREFIX_PATH ${_ph_ros_prefixes})

get_cmake_property(_ph_cache_before CACHE_VARIABLES)
find_package(rclcpp REQUIRED)
find_package(rclcpp_components REQUIRED)
find_package(class_loader REQUIRED)
find_package(ament_index_cpp REQUIRED)
find_package(sensor_msgs REQUIRED)
find_package(nav_msgs REQUIRED)
find_package(tf2_ros REQUIRED)
find_package(rosidl_typesupport_introspection_cpp REQUIRED)
get_cmake_property(_ph_cache_after CACHE_VARIABLES)

set(ENV{AMENT_PREFIX_PATH} "${_ph_saved_ament}")
set(ENV{PYTHONPATH} "${_ph_saved_pythonpath}")

# Every package ROS's configs found is now a cached <Package>_DIR, and some
# have plain names (fastcdr, console_bridge) another plugin may look for later
# and would then be handed ROS's copy of. They are found again on the next
# configure; the imported targets stay with this directory.
foreach(_ph_var ${_ph_cache_after})
    if(_ph_var MATCHES "_DIR$" AND NOT _ph_var IN_LIST _ph_cache_before)
        unset(${_ph_var} CACHE)
    endif()
endforeach()

ph_platform_tag(_ph_platform_tag)
set(_ph_ros_bundle_bin "${PH_PLUGIN_DIR}/ROS/bin/${_ph_platform_tag}")

# The one module that links ROS, mapped by the plugin at run time once it has
# found an installation (src/PhRosRuntime.cpp). Kept out of the plugin module so
# that loads anywhere -- and so a project's ROS assets survive a machine
# without ROS.
add_library(PhantomROSBridge SHARED
    bridge/PhRosBridge.cpp
    bridge/PhRosConvert.cpp
    bridge/PhRosConvert.hpp
    bridge/PhRosMessage.cpp
    bridge/PhRosMessage.hpp
    src/PhRosBackend.hpp)
target_include_directories(PhantomROSBridge PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/bridge)
# The engine first, so its include directories come before ROS's: the ROS
# side carries other copies of libraries the engine's headers use.
target_link_libraries(PhantomROSBridge PRIVATE
    PhEngine
    rclcpp::rclcpp
    rclcpp_components::component
    class_loader::class_loader
    ament_index_cpp::ament_index_cpp
    tf2_ros::tf2_ros
    rosidl_typesupport_introspection_cpp::rosidl_typesupport_introspection_cpp
    ${sensor_msgs_TARGETS}
    ${nav_msgs_TARGETS})
# rclcpp's and the messages' templates put more sections in one object than
# MSVC allows by default.
if(MSVC)
    target_compile_options(PhantomROSBridge PRIVATE /bigobj)
endif()
set_target_properties(PhantomROSBridge PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${_ph_ros_bundle_bin}"
    RUNTIME_OUTPUT_DIRECTORY "${_ph_ros_bundle_bin}"
    PDB_OUTPUT_DIRECTORY "${_ph_ros_bundle_bin}")
if(NOT WIN32)
    # ROS's libraries where they are installed, its vendored ones, and the
    # engine four levels up, as for the plugin module.
    set(_ph_bridge_rpath "${PH_ROS_ROOT_CMAKE}/lib")
    foreach(_ph_vendored ${_ph_ros_vendored})
        if(IS_DIRECTORY "${_ph_vendored}/lib")
            list(APPEND _ph_bridge_rpath "${_ph_vendored}/lib")
        endif()
    endforeach()
    list(APPEND _ph_bridge_rpath "$ORIGIN/../../../..")
    set_property(TARGET PhantomROSBridge APPEND
                 PROPERTY BUILD_RPATH ${_ph_bridge_rpath})
    set_property(TARGET PhantomROSBridge APPEND
                 PROPERTY INSTALL_RPATH ${_ph_bridge_rpath})
    # This reaches only the bridge's own dependencies. What ROS needs below
    # them, and what it opens itself (the middleware, message typesupports),
    # is found by ROS's rpath where its libraries have one, else only on a
    # sourced shell's LD_LIBRARY_PATH -- set before the process starts.
    #
    # The message packages' targets bring their Python bindings too (and with
    # them libpython); only what the bridge calls is kept.
    if(NOT APPLE)
        target_link_options(PhantomROSBridge PRIVATE "LINKER:--as-needed")
    endif()
endif()

# ROS's libraries are the installation's, never copied into the bundle. URDF
# is XML: pugixml::pugixml is the engine's (found there, globally).
ph_add_plugin(ROS NO_VENDOR_DEPS LINK pugixml::pugixml)
add_dependencies(PhantomROS PhantomROSBridge)
target_compile_definitions(PhantomROS PRIVATE
    PH_ROS_BUILD_ROOT="${PH_ROS_ROOT_CMAKE}")
