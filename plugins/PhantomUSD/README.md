# PhantomUSD

Reads Universal Scene Description files (`.usd`, `.usda`, `.usdc`, `.usdz`) as 3D models, through
OpenUSD.

## Importing

A stage is composed of many files: layers it references, textures. A copy into the project packs it
with all of them into one `.usdz`. A reference leaves the file where it is, and so does a file that
is already in the project's folder: it finds the others from there.

## What is read

- The hierarchy, with references, payloads and the selected variants composed, in metres and Y up
  whatever the stage says, standing as in the stage's first frame.
- Meshes, split by the materials of their faces (`GeomSubset`), and `Cube`, `Sphere`, `Cylinder`,
  `Cone`, `Capsule` and `Plane`. Instances share one set of meshes.
- `UsdPreviewSurface` materials with their textures.
- Skeletons and what they bend, each joint a node under its `Skeleton`. A point follows the four
  joints it leans on most.
- Blend shapes, as morph targets. The shapes in between are passed over.
- What moves, as one clip that starts with the stage's first frame: transforms, `SkelAnimation`
  and the weights of blend shapes.
- Cameras with perspective: their field of view, shape, shift and planes.
- `DistantLight`, `SphereLight`, `CylinderLight`, `RectLight` and `DiskLight`, as the directional,
  point or spot light that falls as bright from afar, with their colour temperature, cone and
  whether they cast shadows.
- `default` and `render` purposes, of what is visible.

What is there and not read is named in the log. Not yet: `PointInstancer`, curves and points,
MaterialX materials, and choosing variants. Points that move by themselves (a simulation written
out), visibility, lenses and lights that change stay as they are in the first frame, and
`DomeLight` and cameras without perspective are left out. A subdivision surface is drawn as its
cage, shaded smooth. Of a UDIM texture only the first tile is read, and a sheared transform loses
its shear.

Meshes, skins, materials and textures are known by the path of their prim, or the name of their file:
changes made to one stay with it when the file is exported again with more in it. Renaming the prim
loses them.

## Dependencies

- OpenUSD (TOST-1.0: the Apache License 2.0 with another trademark clause), shared
- oneTBB (Apache-2.0), shared

The recipe in `conan/recipes/` builds the scene description alone, as one library, without Hydra or
Python. oneTBB is the version PhantomOpen3D carries, since a process holds one of the two.

OpenUSD plugins are looked for where `PHANTOM_USD_PLUGINPATH` says, not `PXR_PLUGINPATH_NAME`,
which names those of other applications.

## Build

```sh
cmake -B build -DPH_ENABLE_USD=ON
```
