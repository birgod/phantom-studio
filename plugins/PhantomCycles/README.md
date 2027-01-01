# PhantomCycles

Renders movies with Cycles, Blender's path tracer: what 3D cameras see, with light that goes round between things as it does.

## Dependencies

- Cycles (Apache-2.0)
- Open Image Denoise (Apache-2.0)
- OpenImageIO (Apache-2.0)
- oneTBB (Apache-2.0)

## Build

```sh
cmake -B build -DPH_ENABLE_CYCLES=ON
```

- Apple silicon Macs only. The libraries take long to build the first time.

## Use

Choose Cycles as the Renderer in the Render Movie dialog, or:

```sh
PhantomRuntime … --render show.mov --renderer Cycles --rays 128
```

- The first picture takes a minute or two more: the GPU's kernels are compiled for what the scene has in it, and kept.
- More rays have less noise. What is left is smoothed away unless `--no-denoise` is given.
- It is for rendering only: on stage and in the editor the engine draws as ever.

## Differences

- Light bounces, so that rooms are brighter and shadows softer than the engine draws them.
- Cameras with two eyes, projectors, decals, fog, sprites and materials of one's own are left out or drawn plainer. The render says which at its end.
- Water has its waves and its depth, without the foam.
