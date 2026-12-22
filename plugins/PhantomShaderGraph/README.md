# PhantomShaderGraph

Materials drawn as nodes. A `.shadergraph` asset is a graph of shader nodes ending in a Surface node (PBR or Unlit); a Graph Material draws with it and sets the values and textures the graph names. The shader is compiled as the graph is edited.

## Dependencies

The [shadercross](https://github.com/libsdl-org/SDL_shadercross) tool the engine's own shaders are built with, and the DirectX Shader Compiler it loads. Both go into the bundle and run as a separate program; the engine links neither.

## Build

```sh
cmake -B build -DPH_ENABLE_SHADERGRAPH=ON
```

## Notes

- An exported project does not carry the plugin (`[export] ship = false`), only the shaders compiled here.
- Compiled shaders are kept in the project's `.phantom/shaders/<platform>`, which is not committed. A project opened without the plugin on a machine that has none shows its graph materials in a flat placeholder colour.
- A graph shades the pixels of a mesh and does not move its vertices. Shadows are those of the whole mesh, whatever opacity the graph works out.
- Up to 12 textures a graph (16 when Unlit) and 64 values.
