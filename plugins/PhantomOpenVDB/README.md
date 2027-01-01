# PhantomOpenVDB

Reads smoke, fire and clouds from `.vdb` files, as Houdini, Blender and EmberGen write them.

## Dependencies

- OpenVDB (Apache-2.0)
- oneTBB (Apache-2.0)
- Blosc (BSD-3-Clause), zlib (Zlib)
- Imath (BSD-3-Clause)
- Boost (BSL-1.0)

## Build

```sh
cmake -B build -DPH_ENABLE_OPENVDB=ON
```

## Use

Turn the plugin on for the project (Settings > Plugins). Drop a `.vdb` into the project, and from
there into a 3D scene. Of numbered files (`smoke.0001.vdb`, `smoke.0002.vdb`, ...) any one brings
all of them, and they play as one.

- **Size.** One unit of the file is a metre, and its origin is where the node is.
- **Up.** Blender's files are turned to stand up. Where a file does not say who wrote it, set Up Axis
  on the asset.
- **Frame rate.** A `.vdb` does not have one: set it on the asset.
- **Fire.** Give the Volume a material with a Flame. Heat Scale fits the numbers of the file to it.
- **Detail.** Max Cells is how many cells there are along the longest side: a finer file is made
  coarser.

What has been read is kept in memory, up to 1 GB, so that a loop is read once. Until then frames may
be left out while it plays; a movie render waits for each.

## Limits

- Files are read, not written.
- Nothing moves them but their frames: forces, colliders and particles do not take part, and the
  velocity in a file is not used.
- A level set is shown as solid fog, not as a mesh. Points are left out.
