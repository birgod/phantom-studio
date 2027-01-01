#pragma once

#include "core/PhColor.hpp"
#include "core/PhGradient.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhMark.hpp"

#include <array>
#include <memory>
#include <optional>

class PhGpuCommandBuffer;
struct PhFogUniform;
struct PhFrameLighting;

// What smoke looks like: a mist, a cloud, a fire (PhVolumeMaterialResource).
struct PhVolumeLook {
  // How much a metre of a density of 1 hides: it lets through 1/e to this.
  float opacity = 1.0f;
  PhColor tint{1.0f, 1.0f, 1.0f, 1.0f}; // as on screen
  // How much of the light goes on through what is thick, 0 to 1.
  float scattering = 0.0f;
  // How bright the warm air glows, a metre of it; the colours, as on screen,
  // are from the first warmth that does to the second.
  float flame = 0.0f;
  PhGradient flameColors{{{0.0f, PhColor(0.0f, 0.0f, 0.0f, 1.0f)},
                          {0.25f, PhColor(0.55f, 0.07f, 0.01f, 1.0f)},
                          {0.6f, PhColor(1.0f, 0.42f, 0.06f, 1.0f)},
                          {1.0f, PhColor(1.0f, 0.87f, 0.52f, 1.0f)}}};
  PhVector2f flameHeat{0.1f, 1.0f};
  // Lumps smaller than the cells: how deep they bite, 0 to 1, how large they
  // are in metres, and how fast they rise.
  float detail = 0.0f;
  float detailSize = 0.2f;
  float detailSpeed = 0.2f;

  bool operator==(const PhVolumeLook &) const = default;
};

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
  PhVolumeLook look;
  // Metres from the box's sides that the smoke gets thinner in, so as not to
  // end there all at once.
  float edgeSoftness = 0.0f;
  // How far the lumps have gone, in the box's frame.
  PhVector3f drift = PhVector3f::Zero();
  // PhVolumeSolver::flow, and how many of its texels each way are cells. Null
  // glows nowhere.
  PhGpuTexture *flow = nullptr;
  std::array<uint32_t, 3> flowCells{1, 1, 1};
  // Of each block of `gapBlock` cells of smoke each way, how much smoke and
  // warmth there may be (volume_gaps.hlsli): what is empty is passed by. Null
  // looks everywhere.
  PhGpuTexture *gaps = nullptr;
  uint32_t gapBlock = 8;
  // Of each pixel, at most; no more than one a cell.
  int steps = 128;
  // Of a view's masks in place of its picture (PhViewPasses::mark). An R8 is
  // open then, and the depth attachment has the smoke's as well.
  std::optional<PhMark> mark;
};

// What gets to the parts of the smoke from the scene's lamps, through the rest
// of it and past what stands in the way, other smoke too.
class PH_API PhVolumeLight {
public:
  // Cells along the longest side of the box, at most.
  static constexpr uint32_t MaxCells = 64;
  // Other smoke that shades it (PhFrameLighting::smokes), the nearest.
  static constexpr size_t MaxOthers = 4;

  PhVolumeLight();
  ~PhVolumeLight();

  // For `draw`'s lighting, outside a pass and before the view is drawn. The
  // last view's stays as it was. False when there is none.
  bool prepare(PhGpuCommandBuffer &commands, PhGpuTexture &smoke,
               const PhVolumeDraw &draw);
  // Null until then.
  PhGpuTexture *texture() const { return _isReady ? _texture.get() : nullptr; }
  void release();

private:
  std::unique_ptr<PhGpuTexture> _texture;
  bool _isReady = false;
};

// Over what is there, in a pass on PhPostProcessChain::HdrFormat with a depth
// attachment, which it leaves alone. `light` is a PhVolumeLight's for this
// view; without it the lamps are dark. False when there is nothing to draw
// with.
PH_API bool phDrawVolume(PhGpuCommandBuffer &commands, PhGpuTexture &smoke,
                         PhGpuTexture *light, const PhVolumeDraw &draw);
