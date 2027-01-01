#pragma once

// How a view wants surfaces shaded.
//
// A separate axis from PhRender3dMode: that one says whether editor-only things
// are drawn, this one says what the geometry looks like. Neither implies the
// other, so they are not folded into one enum.
//
// Only Full shows the scene's own light. The others are for working in: they
// are lit from where they are seen, have no sky, fog or effects, and so show a
// scene that nobody has lit yet, and cost what the shapes cost.
//
// Its own header because both the scene (which chooses the mode) and the
// materials in resource/3d (which answer it) need it, and neither should have
// to include the other's world to get one enum.
enum class PhShadingMode {
  // Every material with its own shader: Shader, PBR, Lit, Unlit.
  Full,
  // What things are made of: their colours and pictures, with the lightweight
  // shaders. PBR draws through the Lit model. Decals are there as well.
  Simple,
  // Triangle edges only, but of a mesh whose edges would be one on the other a
  // coarser one (PhMesh3dResource::viewSeen).
  Wireframe,
  // Shapes only: every surface in the same grey. What is seen through still is.
  Solid,
};
