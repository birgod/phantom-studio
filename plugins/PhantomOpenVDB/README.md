# PhantomOpenVDB

Reads smoke, fire, clouds and shapes from `.vdb` files, as Houdini, Blender and EmberGen write them,
and writes the smoke of a scene to such files.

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

### Shapes

A file with a shape (a level set) and no smoke, such as a liquid or a rock, comes into a 3D scene as a
**Volume Mesh**: its surface, as a mesh like any other. It takes materials, throws shadows, is a
collider's shape with Drawn Mesh, and what comes after it in the list (Decimate, Smooth, a Geometry
Graph) changes it. Any other node gets one under Add Component > Geometry.

- **Offset.** Further out than the file has it, or further in, by up to about three of its cells.
- **Threshold.** Of smoke, how thick it is where the surface goes.
- **Colour.** `Cd` or `color` in the file goes into the mesh, and a material's own multiplies it.
- **Triangles.** Max Cells makes all of it coarser; Simplify takes triangles away where it is flat.

Numbered files play, each with a mesh of its own.

### Writing

Right-click a scene or a node in the outliner, choose Export... and a name that ends in `.vdb`.

- **One moment.** What the Volume Fields under it hold as they are then: play the scene, and pause it
  where it looks right.
- **All of it.** Record the smoke with a Simulation Cache, choose Play Back there, and export. Every
  frame that was recorded becomes a numbered file, `smoke.0001.vdb` and on. Record with the frame
  rate the other program has: Houdini and Blender begin with 24.
- **Channels.** `density`; `temperature` where it is warm; `Cd`, the colour, where it is not white.
- **Place.** As in the scene, one unit to the metre, with Y up. Houdini has the same; in Blender turn
  it by 90° about X.

Several Volume Fields get a file each, with the name of their node. Files nobody was asked about are
not replaced. What a recording keeps of each number is a byte, a few thousandths off; one moment is
written as it is worked out.

## Limits

- The velocity of the air is not written, and neither is how the smoke is drawn: the material, the
  opacity and the soft edge of the box are set in the other program.
- A box that moves while it is recorded is written where it is when it is exported.
- Nothing moves them but their frames: forces, colliders and particles do not take part, and the
  velocity in a file is not used.
- The frames of a Volume Mesh are not blended into each other, and have no motion blur. It has no
  texture coordinates, so a picture in its material does not lie on it.
- Points are left out.
