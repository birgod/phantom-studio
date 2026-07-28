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
