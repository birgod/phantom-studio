#pragma once

#include "core/PhColor.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhGpuPoints.hpp"
#include "render/PhMark.hpp"
#include "render/PhPostProcessChain.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

class PhGpuBuffer;
class PhGpuCommandBuffer;
class PhGpuTexture;
struct PhFogUniform;

// Lines between points on the GPU that are near one another. A compute shader
// finds the nearest of each in a grid of them (PhPointGrid) and puts the lines
// down; how many there are stays on the GPU.
class PH_API PhPointLinks {
public:
  // Of one point, to those that come after it: each two are joined once.
  static constexpr int MostOfEach = 8;
  // Of more points, only the first so many are joined.
  static constexpr uint32_t MostPoints = 500'000;

  struct Finding {
    PhGpuBuffer *points = nullptr;
    PhPointLayout layout = PhPointLayout::Full;
    uint32_t count = 0;
    // How far a line reaches in the points' own space, fading out up to there.
    float distance = 0.2f;
    int most = 4;
    float opacity = 1.0f;
    // They take the colours of the points they join, or none.
    bool colored = true;
  };

  struct View {
    // The pass that is open. Without a depth buffer nothing hides them.
    PhGpuTextureFormat colorFormat = PhPostProcessChain::HdrFormat;
    bool hasDepth = true;
    PhGpuSampleCount sampleCount = PhGpuSampleCount::Count1;
    // From the points' space to the world.
    PhMatrix4f model = PhMatrix4f::Identity();
    PhMatrix4f viewProjection = PhMatrix4f::Identity();
    PhVector3f cameraPosition{0.0f, 0.0f, 0.0f};
    float viewportHeight = 0.0f; // pixels
    const PhFogUniform *fog = nullptr;
    // They fade into what is less than `softness` metres behind them, which
    // takes the scene's depth (PhSceneDepth).
    PhGpuTexture *sceneDepth = nullptr;
    float softness = 0.0f;
    float width = 0.01f; // in the world
    PhColor tint = PhColor::White;
    float brightness = 1.0f;
    // They add their light rather than cover.
    bool additive = true;
    // Of a view's masks in place of its picture: which one of them
    // (PhViewPasses::mark). An R8 and a depth buffer are open then.
    std::optional<PhMark> mark;
  };

  PhPointLinks();
  ~PhPointLinks();

  // Finds them anew. `room` as PhPointGrid::build's. Outside any pass. False
  // when the GPU would not, and there are none.
  bool find(PhGpuCommandBuffer &commands, const Finding &finding,
            uint32_t room = 0);
  // None any more.
  void clear();
  bool isEmpty() const;

  // Inside a render pass of `view`'s formats. A float target takes linear
  // light, any other the signal of a display.
  void draw(PhGpuCommandBuffer &commands, const View &view) const;

  // A line as it is on the GPU.
  struct Line {
    struct End {
      float position[3];
      uint32_t color[2]; // four halves; an alpha of 0 at both: there is none
    };
    End ends[2];
  };
  static_assert(sizeof(Line) == 40);
  // Those there are. ⚠️ Waits for the GPU: for tests and diagnosis.
  std::vector<Line> read() const;

  void release();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
