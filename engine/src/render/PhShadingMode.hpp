#pragma once

// How a view wants surfaces shaded.
//
// A separate axis from PhRender3dMode: that one says whether editor-only things
// are drawn, this one says what the geometry looks like. Neither implies the
// other, so they are not folded into one enum.
//
// Its own header because both the scene (which chooses the mode) and the
// materials in resource/3d (which answer it) need it, and neither should have
// to include the other's world to get one enum.
enum class PhShadingMode {
  // Every material with its own shader: Shader, PBR, Lit, Unlit.
  Full,
  // The lightweight shaders only. PBR draws through the Lit model, which keeps
  // the lights and the base colour and drops the microfacet evaluation and the
  // environment -- a scene too heavy to inspect at full quality still reads.
  Simple,
  // Triangle edges only.
  Wireframe,
};
