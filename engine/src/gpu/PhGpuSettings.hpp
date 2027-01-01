#pragma once

#include "reflection/PhApi.hpp"
#include "settings/PhSettings.hpp"

// Requested multisampling. Auto takes the best the device supports; an explicit
// count that the device cannot do falls back to Auto rather than failing.
enum class PhMsaaMode {
  Auto,
  Off,
  X2,
  X4,
  X8,
};

// Personal, not shared: how much multisampling costs depends on the GPU in
// front of the person using it, not on a decision the project made.
class PH_API PhGpuSettings : public PhSettings {
public:
  PhMsaaMode msaa = PhMsaaMode::Auto;
  // PhRender3dContext::meshError; 0 draws every mesh of a model whole.
  float meshError = 1.0f;
  // Coarser still in an editor view for as long as something moves in it, when
  // it cannot keep up (PhMovingDetail).
  bool coarserWhileMoving = true;
  // What is hidden behind walls and other large things is not drawn
  // (PhViewOccluders).
  bool occlusionCulling = true;
  // Whether the editor has the textures of models compressed
  // (PhPictureCompressor).
  bool compressTextures = true;
};
