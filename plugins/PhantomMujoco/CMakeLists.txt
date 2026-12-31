cmake_minimum_required(VERSION 3.27)

project(PhantomMujoco)

ph_plugin_begin(Mujoco)

# lld and mold (3.1) refuse libmujoco.so ("version definition index 0 ... out of
# bounds", "invalid version index 0": the library gives some of its defined
# symbols the local version). The GNU linker takes it, so what links MuJoCo here
# -- the plugin and its tests -- uses that.
if(CMAKE_LINKER_TYPE MATCHES "^(LLD|MOLD)$")
    set(CMAKE_LINKER_TYPE BFD)
endif()

if(PH_USE_CONAN)
    ph_conan_install()
endif()

# Global: the VRM plugin's physics tests compile this backend's provider and
# link what it links, from their own directory.
find_package(mujoco CONFIG REQUIRED GLOBAL)
# pugixml::pugixml is the engine's (found there, globally): see its CMakeLists.

# mujoco is a shared library: on Windows its DLL is vendored from the package's
# bin, which nothing else would point the bundling step at.
ph_add_plugin(Mujoco
    LINK mujoco::mujoco pugixml::pugixml
    RUNTIME_DIRS ${mujoco_BIN_DIRS_RELEASE})

# MuJoCo's SDF, elasticity, actuator and sensor plugins are runtime-loaded
# modules rather than link dependencies. Ship them inside this plugin bundle so
# an MJCF using <extension> does not depend on a separate MuJoCo installation.
#
# The bundled copy is rebuilt from the package every time, including when the
# package ships none. Modules left over from the previous MuJoCo link against
# its libmujoco, so loading one maps a second MuJoCo into the process and the
# first import aborts ("resource decoder 'model/obj' is already registered").
add_custom_command(TARGET PhantomMujoco POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E rm -rf
        "$<TARGET_FILE_DIR:PhantomMujoco>/mujoco_plugin"
    VERBATIM)
if(DEFINED mujoco_BIN_DIRS_RELEASE AND
   EXISTS "${mujoco_BIN_DIRS_RELEASE}/mujoco_plugin")
    add_custom_command(TARGET PhantomMujoco POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${mujoco_BIN_DIRS_RELEASE}/mujoco_plugin"
            "$<TARGET_FILE_DIR:PhantomMujoco>/mujoco_plugin"
        COMMENT "Bundling MuJoCo runtime plugins"
        VERBATIM)
endif()
