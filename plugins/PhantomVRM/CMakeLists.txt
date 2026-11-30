cmake_minimum_required(VERSION 3.27)

project(PhantomVRM CXX)

ph_plugin_begin(VRM)

# No dependencies: glTF and JSON are the engine's.
ph_add_plugin(VRM NO_VENDOR_DEPS)

# MToon, into the bundle beside the module: plugin://VRM/shaders/...
ph_compile_shaders(PhantomVRMShaders
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/shaders
    OUTPUT_DIR ${PH_PLUGIN_DIR}/VRM/shaders
    INCLUDE_DIRS ${CMAKE_SOURCE_DIR}/engine/src/shader
    VARIANTS
        "mtoon.frag|mtoon.frag.hlsl|"
        "mtoon_outline.frag|mtoon.frag.hlsl|PH_MTOON_OUTLINE"
        "mtoon_outline.vert|mtoon_outline.vert.hlsl|"
        "mtoon_outline_instanced.vert|mtoon_outline.vert.hlsl|PH_INSTANCED"
)
add_dependencies(PhantomVRM PhantomVRMShaders)
