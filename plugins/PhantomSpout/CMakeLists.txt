cmake_minimum_required(VERSION 3.16)

project(PhantomSpout CXX)

ph_plugin_begin(Spout)

# Spout shares Direct3D 11 textures between processes, so there is nothing to
# build anywhere but Windows.
if(NOT WIN32)
    return()
endif()

if(PH_USE_CONAN)
    ph_conan_install()
endif()

# SpoutDX (BSD-2-Clause), static and absorbed into the plugin's DLL.
find_package(spout2 CONFIG REQUIRED)

ph_add_plugin(Spout LINK Spout2::SpoutDX)

# Spout's headers pull in windows.h; keep its min/max macros away from the
# standard library in this plugin's own sources.
target_compile_definitions(PhantomSpout PRIVATE NOMINMAX)

# The licence of the SDK compiled into the plugin travels with it. Linked
# statically, it is not among the libraries the bundler vendors (and takes the
# licences of), so it is copied by hand. Conan names its folders per
# configuration; the plugin needs only one.
foreach(CONFIG RELEASE RELWITHDEBINFO MINSIZEREL DEBUG)
    if(NOT SPOUT2_PACKAGE_DIR AND spout2_PACKAGE_FOLDER_${CONFIG})
        set(SPOUT2_PACKAGE_DIR "${spout2_PACKAGE_FOLDER_${CONFIG}}")
    endif()
endforeach()
add_custom_command(TARGET PhantomSpout POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory
        "${PH_PLUGIN_DIR}/Spout/licenses/third_party/spout2"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${SPOUT2_PACKAGE_DIR}/licenses/LICENSE"
        "${PH_PLUGIN_DIR}/Spout/licenses/third_party/spout2/LICENSE"
    VERBATIM
)
