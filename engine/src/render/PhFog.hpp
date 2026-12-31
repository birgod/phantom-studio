#pragma once

#include "core/PhColor.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhEnvironmentMap.hpp"

#include <memory>

class PhGpuCommandBuffer;
struct PhFrameLighting;

// Air one can see: it hides what is far behind light of its own. Lengths are
// metres, up is +Y.
struct PhFogSettings {
  // A metre: about 1 / density hides two thirds.
  float density = 0.02f;
  // As thick up to `height`, and above it thinner by a factor of e every
  // 1 / falloff. 0 is as thick everywhere.
  float height = 0.0f;
  float falloff = 0.0f;
  float start = 0.0f; // how far from the eye it begins
  float end = 0.0f;   // and ends, past which it grows no thicker; 0: nowhere
  float most = 1.0f;  // how much it hides at the most
  // As the display shows it, times `brightness` as light.
  PhColor color{0.7f, 0.75f, 0.8f, 1.0f};
  float brightness = 1.0f;
  // How much of that light is what the surroundings have behind it instead of
  // the colour: a sky's horizon. By `around`, 0..1.
  float environment = 0.0f;
  PhLightAround around;
  // How much of it there is before nothing at all: a sky, a background.
  float sky = 1.0f;
  // How much of the light of the lamps that cast shadows it sends to the eye;
  // 0 leaves them out, and costs nothing.
  float shafts = 0.0f;
  // How much of that goes on the way it came, 0..1: the more, the brighter
  // they are towards the lamp.
  float shaftFocus = 0.5f;
  float shaftDistance = 50.0f; // how far off they are seen
};

// Must match FogBlock in shader/fog.hlsli. All zero is no fog. The last of
// `shape` and of `ahead` are for a surface to say how it is laid
// (shader/blended.hlsli).
struct PhFogUniform {
  float light[4] = {};
  float shape[4] = {};
  float eye[4] = {};
  float ahead[4] = {};
  float limits[4] = {};
  float around[3][4] = {};
};

PH_API PhFogUniform phPackFog(const PhFogSettings &fog,
                              const PhMatrix4f &viewProjection,
                              const PhVector3f &eye);

// Draws it over a view's opaque part, from that part's depth.
class PH_API PhFogRenderer {
public:
  struct View {
    PhMatrix4f viewProjection = PhMatrix4f::Identity();
    PhVector3f eye{0.0f, 0.0f, 0.0f};
    // The part of the target it is drawn into, in pixels.
    int x = 0, y = 0, width = 0, height = 0;
    PhGpuSampleCount sampleCount = PhGpuSampleCount::Count1;
    PhGpuTexture *sceneDepth = nullptr; // PhSceneDepth's
    const PhFrameLighting *lighting = nullptr;
  };

  PhFogRenderer();
  ~PhFogRenderer();

  PhFogRenderer(const PhFogRenderer &) = delete;
  PhFogRenderer &operator=(const PhFogRenderer &) = delete;

  // What shafts there are, for the draw() that follows. Outside any pass.
  void prepare(PhGpuCommandBuffer &commands, const PhFogSettings &fog,
               const View &view);
  // Inside a pass of PhPostProcessChain::HdrFormat with a depth buffer.
  void draw(PhGpuCommandBuffer &commands, const PhFogSettings &fog,
            const View &view);

private:
  std::unique_ptr<PhGpuTexture> _marched;
  std::unique_ptr<PhGpuTexture> _smooth;
  bool _hasShafts = false;
};
