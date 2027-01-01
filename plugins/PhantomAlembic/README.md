# PhantomAlembic

Reads models that move and change their shape from `.abc` files, as Houdini, Maya and Blender write
them: a simulated cloth, a liquid, a creature, a flight of debris.

## Dependencies

- Alembic (BSD-3-Clause)
- Imath (BSD-3-Clause)

## Build

```sh
cmake -B build -DPH_ENABLE_ALEMBIC=ON
```

## Use

Turn the plugin on for the project (Settings > Plugins). Drop an `.abc` into the project, and from
there into a 3D scene. It comes with one animation that plays all of it, from the first moment of
the file.

- **What is read.** Transforms, meshes, curves (as lines), cameras with their focal length,
  UVs, vertex colours and normals.
- **Moving Mesh.** A mesh whose points move has this component beside its Mesh. The animation moves
  its Time; Smooth goes on between the moments of the file.
- **Size.** One unit of the file is a metre, and a centimetre in one that Maya wrote. Otherwise set
  Scale on the asset.
- **Materials.** An `.abc` has none. Each set of faces that has a name becomes one material, for
  you to fill in.

The moments of a mesh are read while it plays and kept in memory, up to 1 GB for all there are, so
that a loop is read once. Until then moments may be left out; a movie render waits for each. An
exported app takes the `.abc` along.

## Limits

- Files are read, not written. Those of before 2013 (HDF5) are not read.
- Points, NURBS surfaces and lights are left out.
- What the file shows and hides as time goes is shown all along.
- A subdivision surface is shown as its cage, shaded smooth. A curve goes straight from point to
  point.
- Where each moment is another mesh (a liquid), nothing goes between two of them, and there is no
  motion blur.
- Copies of a mesh do not move point by point.
