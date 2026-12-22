# PhantomShaderGraph

Materials and 2D layers drawn as nodes. A `.shadergraph` asset is a graph of shader nodes ending in a Surface node (PBR or Unlit); a Graph Material draws with it and sets the values and textures the graph names. A `.layershader` asset is the same for a layer of a composite: it ends in a Layer Output node, reads the layer's picture with a Picture node, and is drawn by the Shader Graph component beside the layer's renderer. The shader is compiled as the graph is edited.

## Dependencies

The [shadercross](https://github.com/libsdl-org/SDL_shadercross) tool the engine's own shaders are built with, and the DirectX Shader Compiler it loads. Both go into the bundle and run as a separate program; the engine links neither.

## Build

```sh
cmake -B build -DPH_ENABLE_SHADERGRAPH=ON
```

## Notes

- An exported project does not carry the plugin (`[export] ship = false`), only the shaders compiled here.
- Compiled shaders are kept in the project's `.phantom/shaders/<platform>`, which is not committed. A project opened without the plugin on a machine that has none shows its graph materials in a flat placeholder colour and its layers as they are without the graph.
- A graph shades the pixels of a mesh and does not move its vertices. Shadows are those of the whole mesh, whatever opacity the graph works out.
- Colours are linear in a material's graph, and as seen on screen in a layer's.
- A layer has one graph, and not beside a colour adjustment, a text or a vector shape: put those on a canvas and the graph on the layer that shows it.
- Angles are in degrees, counterclockwise, as a layer's rotation is.
- Blur reads the picture up to 128 times a pixel, in one pass: good for a radius of about 25 px, not for a wide glow.
- A timeline keys the values a layer's graph names, on the layer's Shader Graph component. It cannot reach those of a material, which is an asset and no object of the scene.
- Up to 12 textures a graph (16 when Unlit, 15 for a layer) and 64 values.
