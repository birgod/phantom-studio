cmake_minimum_required(VERSION 3.16)

project(PhantomMujoco)

ph_plugin_begin(Mujoco)

if(USE_CONAN)
    conan_install()
endif()

find_package(mujoco CONFIG REQUIRED)
find_package(pugixml CONFIG REQUIRED)

ph_add_plugin(Mujoco
    LINK mujoco::mujoco pugixml::pugixml)

# MuJoCo's SDF, elasticity, actuator and sensor plugins are runtime-loaded
# modules rather than link dependencies. Ship them inside this plugin bundle so
# an MJCF using <extension> does not depend on a separate MuJoCo installation.
if(DEFINED mujoco_BIN_DIRS_RELEASE AND
   EXISTS "${mujoco_BIN_DIRS_RELEASE}/mujoco_plugin")
    add_custom_command(TARGET PhantomMujoco POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${mujoco_BIN_DIRS_RELEASE}/mujoco_plugin"
            "$<TARGET_FILE_DIR:PhantomMujoco>/mujoco_plugin"
        COMMENT "Bundling MuJoCo runtime plugins"
        VERBATIM)
endif()
