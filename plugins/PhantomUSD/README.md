# PhantomUSD

Reads Universal Scene Description files (`.usd`, `.usda`, `.usdc`, `.usdz`) as 3D models, and writes
3D scenes as such files, through OpenUSD.

## Importing

A stage is composed of many files: layers it references, textures. A copy into the project packs it
with all of them into one `.usdz`. A reference leaves the file where it is, and so does a file that
is already in the project's folder: it finds the others from there.

## What is read

- The hierarchy, with references, payloads and variants composed, in metres and Y up
  whatever the stage says, standing as in the stage's first frame.
- Meshes, split by the materials of their faces (`GeomSubset`), and `Cube`, `Sphere`, `Cylinder`,
  `Cone`, `Capsule` and `Plane`. Instances share one set of meshes.
- `PointInstancer`, as Mesh Copies: one node for each mesh of a prototype, with its places, those of
  nested instancers multiplied out, up to 1,000,000. A colour for each instance is that of a mesh
  that has none of its own.
- `UsdPreviewSurface` materials with their textures, those of the clear coat too.
- MaterialX materials written inside the file: `open_pbr_surface`, `standard_surface`, `gltf_pbr`
  and `UsdPreviewSurface`, with images, how they are laid out, and what a texture can be scaled and
  moved by. Where a node is not read (noise, say) and the material has a `UsdPreviewSurface` as well,
  that one is taken. So is its occlusion, where the other has no place for it.
- Skeletons and what they bend, each joint a node under its `Skeleton`. A point follows the four
  joints it leans on most.
- Blend shapes, as morph targets. The shapes in between are passed over.
- What moves, as one clip that starts with the stage's first frame: transforms, `SkelAnimation`
  and the weights of blend shapes, and how wide a camera sees.
- Meshes that move by themselves, as a simulation or a creature is written out: see below.
- Cameras with perspective: their field of view, shape, shift and planes.
- `DistantLight`, `SphereLight`, `CylinderLight`, `RectLight` and `DiskLight`, as the directional,
  point, rectangle or disk light that falls as bright from afar, with their colour temperature and
  whether they cast shadows. One with a cone is a spot light, which has no size.
- `default` and `render` purposes, of what is visible.
- Rigid bodies, colliders and joints (UsdPhysics); see below.

What is there and not read is named in the log. Not yet: curves and points, and `.mtlx` files, which
USD needs MaterialX itself for. How much light goes through or into a material is one number here,
not a texture, and how thick a solid one is no OpenPBR or Standard Surface says: it is as thick as a
new material is. A `PointInstancer` stands as in the first frame, and nothing in it bends or moves.
Visibility, lights and the planes of a camera that change stay as they are in the first frame, and
`DomeLight` and cameras without perspective are left out. A subdivision surface is drawn as its
cage, shaded smooth. Of a UDIM texture only the first tile is read, and a sheared transform loses
its shear (in a `PointInstancer`, that of instancers nested in unevenly sized ones).

## Meshes that move by themselves

A mesh whose points, faces, texture coordinates or colours have time samples comes with a Moving Mesh
beside it, and so does a shape whose measures have them. Its moments are read from the file as it
plays, ahead of the time, and the clip of the model moves it like all else.

- Where the faces stay the same, also when the file says them again in every frame, it goes smoothly
  from one moment to the next. Where they change, each is shown until the next.
- It may begin with nothing and be gone at times.
- Instances share what is read. Copies (`PointInstancer`) and a mesh that a skeleton or blend shapes
  bend as well stay as in the first frame, and the log says so.
- What it collides with is its shape in the first frame.
- Value clips are read. Imported, the whole of it is packed into one file.
- What writes over the file of a mesh that plays should put a new one in its place, as OpenUSD and an
  import do, and not cut the old one short.
- On Windows a `.usdz` whose meshes play is kept in memory as a whole, for it to be replaced
  meanwhile. A very large one takes less as a `.usdc` that is referenced, not copied in.

## Variants

Select the model in the asset browser: each variant set of the file has a row to choose from, the
sets nearest the root first, and up to 100. The choice is saved with the asset, and the file stays as
it is.

A model is read again when another variant is chosen, and its parts stay the ones they were: models
already in a scene show the new shapes, colours and textures of the parts they have. They keep the
nodes they were built with, so a variant that adds or takes away parts, or gives them other
materials, shows in a model placed afterwards.

## Physics

A model placed in a scene has the bodies, colliders and joints its file says, as components on its
nodes. A collider without a body stands still, and so does what a joint to nothing holds on to. They
move once the scene has a Physics World; a file with a `PhysicsScene` brings one, with its gravity,
which goes for the model alone.

- Mass, where it lies and how it resists being turned: from what the file says of them, or from
  densities and volumes.
- Colliders that are a `Cube`, `Sphere`, `Capsule`, `Cylinder`, `Plane` or `Cone`, or a mesh: as it
  is, as its hull, or as the hull of its bounds. One that is not drawn collides all the same. A
  convex decomposition is one hull on what moves.
- Dynamic friction and restitution, collision groups (up to 14) and filtered pairs. The engine
  multiplies the friction of two that touch.
- Revolute, prismatic, spherical and fixed joints, and those that limits make one of them or several
  at once, with their limits, the forces that break them and force drives, which become actuators.
  What a joint holds together does not collide, unless the file says so of one that holds on to what
  stands still. Limits and targets are counted from where the bodies stand in the file.

Not read: distance joints, the cone of a spherical one, drives that say an acceleration, merged
groups, what a `PointInstancer` puts about, and what other programs add of their own (PhysX's
schemas).

## Exporting

Export... in the menu of a 3D scene or a node in the Outliner writes it with what is under it: a
`.usdz` has its pictures in it, and the others have them in a folder beside the file, named after it.
It is written as it stands, in metres and Y up:

- the nodes, but those that are off
- meshes as they are drawn, a mesh of several nodes once
- materials, as `UsdPreviewSurface`, with their pictures. One that is more than that has places for
  (the weight and colour of the highlight, a rough diffuse, fuzz, anisotropy, a coat with an index of
  refraction or normals of its own, light that goes through or into it) is said in full beside it, as MaterialX's `open_pbr_surface`
- Mesh Copies, as a `PointInstancer`
- cameras and lights
- bodies, colliders, joints and the servos on them; a body under another, as a robot's links are,
  stands in the world, since no stage has one move with the other

Skeletons, blend shapes and animations are not written: a bent mesh is written bent. A program that
does not know MaterialX shows the `UsdPreviewSurface`, without what is in the other alone: a clear
coat then has the normals of what it covers. A light's range is lost, and text, particles, triggers,
collision layers and the rest have no place in the file either; what was left out is told when it is
written.

## Changing the file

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
