cmake_minimum_required(VERSION 3.27)

project(PhantomOpen3D)

ph_plugin_begin(Open3D)

if(PH_USE_CONAN)
    ph_conan_install()
endif()

find_package(Threads REQUIRED)
find_package(Open3D CONFIG REQUIRED)

ph_add_plugin(Open3D
    LINK Open3D::Open3D)
# Open3D's export names X11, OpenGL and curl's libraries for the parts that
# draw and download; the plugin uses neither, and should not need them to load.
if(UNIX AND NOT APPLE)
    target_link_options(PhantomOpen3D PRIVATE -Wl,--as-needed)
endif()
