#pragma once

#include "core/PhColor.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

class PhGpuCommandBuffer;
struct PhFogUniform;
struct PhFrameLighting;

// The smoke of a PhVolumeSolver, as one view sees it.
struct PhVolumeDraw {
  // The view, as the pass that is open has it.
  PhMatrix4f viewProjection = PhMatrix4f::Identity();
  PhVector3f cameraPosition = PhVector3f::Zero();
  PhGpuSampleCount sampleCount = PhGpuSampleCount::Count1;
  PhGpuTexture *sceneDepth = nullptr; // PhSceneDepth's; null hides nothing
  const PhFogUniform *fog = nullptr;
  // Null shows it as if light came evenly from everywhere.
  const PhFrameLighting *lighting = nullptr;

  // The box's frame, whose middle is 0, to the world; it can be turned back.
  // Its scale stretches the smoke, which hides as much as before.
  PhMatrix4f world = PhMatrix4f::Identity();
  PhVector3f size{2.0f, 2.0f, 2.0f}; // what the smoke's cells cover, in metres
  float cellSize = 1.0f / 32.0f;
  // How much a metre of a density of 1 hides: it lets through 1/e to this.
  float opacity = 1.0f;
  PhColor tint{1.0f, 1.0f, 1.0f, 1.0f}; // linear light
  // Of each pixel, at most; no more than one a cell.
  int steps = 128;
};

// Over what is there, in a pass on PhPostProcessChain::HdrFormat with a depth
// attachment, which it leaves alone. False when there is nothing to draw with.
PH_API bool phDrawVolume(PhGpuCommandBuffer &commands, PhGpuTexture &smoke,
                         const PhVolumeDraw &draw);
