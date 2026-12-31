#pragma once

#include "core/PhColor.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhToneMapping.hpp"

#include <array>
#include <cstdint>
#include <memory>

class PhGpuCommandBuffer;
class PhGpuTexture;
class PhGpuSampler;
class PhTextureResource;

// The light from all round, no finer than which side it comes from: for each of
// red, green and blue how much more there is towards xyz, and w from all round.
struct PhLightAround {
  std::array<PhVector4f, 3> channels{
      PhVector4f(0, 0, 0, 0), PhVector4f(0, 0, 0, 0), PhVector4f(0, 0, 0, 0)};
};

// How a world direction maps into an environment image. Every layout is a 2D
// texture, so any PhTextureResource can be an environment -- including a
// camera's render target or a live video feed.
enum class PhEnvironmentLayout : int32_t {
  Equirectangular = 0,
  // A horizontal cross, 4 columns by 3 rows, which is how cube maps ship as a
  // single file.
  CubemapCross = 1,
  // Angular fisheye of the upper hemisphere, zenith at the centre.
  Domemaster = 2,
};

// The width-to-height ratio a layout is written at. A layout is a way of
// unrolling directions onto a rectangle, and each unrolls onto a particular
// rectangle: 360x180 degrees is 2:1, a horizontal cross is 4 cells by 3, a
// fisheye disc is square. Anything sized differently is stretched.
constexpr float phEnvLayoutAspect(PhEnvironmentLayout layout) {
  switch (layout) {
  case PhEnvironmentLayout::CubemapCross:
    return 4.0f / 3.0f;
  case PhEnvironmentLayout::Domemaster:
    return 1.0f;
  case PhEnvironmentLayout::Equirectangular:
    break;
  }
  return 2.0f;
}

// The direction a point of a layout stands for, as `environment.hlsli` has it:
// uv from the top left. False where the layout has none (a domemaster's
// corners, the blank cells of a cross).
PH_API bool phEnvUvToDirection(const PhVector2f &uv, PhEnvironmentLayout layout,
                               PhVector3f &direction);

// The environment as the renderer sees it for one frame. Filled by
// PhEnvironmentComponent3d; read by the background pass and by lit materials.
struct PhEnvironmentRenderData {
  // Source image, for drawing the backdrop.
  PhGpuTexture *source = nullptr;
  PhGpuSampler *sourceSampler = nullptr;
  // Prefiltered lighting, both equirectangular whatever the source layout is.
  PhGpuTexture *irradiance = nullptr;
  PhGpuTexture *reflection = nullptr;
  PhGpuSampler *mapSampler = nullptr;
  uint32_t reflectionMipCount = 1;

  PhEnvironmentLayout layout = PhEnvironmentLayout::Equirectangular;
  PhColor tint = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  float intensity = 1.0f;
  float lightingIntensity = 1.0f;
  float rotation = 0.0f; // radians, about the world up axis
  bool showBackground = true;

  // How the scene's light is fitted into the display range. Grading belongs to
  // the scene rather than to whoever is looking at it: a scene is authored to
  // look a certain way, and the viewport, a render texture and an output should
  // agree about that. (The viewport also has no scene camera to carry it.)
  PhToneMapping toneMapping = PhToneMapping::ACES;
  float exposure = 1.0f;
  // The intensity is in candela per square metre, for the camera's exposure to
  // scale.
  bool isInUnits = false;

  // Surroundings that are near, the walls of a room: what a mirror shows of
  // them depends on where in the room it is. `toBox` takes the world to the
  // room as -1..1 each way, and `takenAt` is where they were seen from.
  bool isRoom = false;
  PhMatrix4f toBox = PhMatrix4f::Identity();
  PhVector3f takenAt{0.0f, 0.0f, 0.0f};
};

// Prefiltered lighting derived from an environment image: one small map holding
// the irradiance arriving at a surface facing each direction, and one mip chain
// holding the reflection a surface of each roughness would show.
//
// Both are stored equirectangular regardless of the source layout, so materials
// have one sampling path and the layout only matters at prefilter time.
//
// Convolving is expensive, so it happens when the source changes rather than
// every frame -- markDirty() is what says it did.
class PH_API PhEnvironmentMap {
public:
  PhEnvironmentMap();
  ~PhEnvironmentMap();

  PhEnvironmentMap(const PhEnvironmentMap &) = delete;
  PhEnvironmentMap &operator=(const PhEnvironmentMap &) = delete;

  // Re-convolve from `source` if anything changed since the last call. Cheap
  // when nothing is dirty.
  //
  // Runs on a command buffer of its own, submitted before it returns, rather
  // than recording into the frame's. The reflection map is written one mip
  // level at a time and then sampled across its whole chain by the materials;
  // expressing that ordering through a separate submission is what guarantees
  // the writes land first, instead of trusting a hazard tracker to follow
  // every subresource. Getting this wrong reads uninitialized memory, which
  // shows up as reflections that are randomly black or speckled while the
  // backdrop -- which samples the source directly -- looks perfectly fine.
  //
  // Takes the resource rather than its GPU texture so it can watch the content
  // version: a texture that is rewritten in place -- a video frame, a camera's
  // target -- keeps the same PhGpuTexture, and comparing pointers would never
  // notice that the pixels it convolved are gone.
  bool update(PhTextureResource &source, PhEnvironmentLayout layout);
  // Convolve what `source` holds now, whatever was convolved before. What draws
  // it has to have been submitted.
  bool update(PhGpuTexture &source, PhGpuSampler &sampler,
              PhEnvironmentLayout layout);

  // How many texels the sharpest reflection is across, and how many directions
  // a rough one is made of. A sky is fine with the 256 of either it has unless
  // told; a mirror ball in a room wants more of the first.
  void setDetail(int reflectionWidth, uint32_t samples);

  // Force the next update() to re-convolve, for a source that changes without
  // saying so.
  void markDirty();

  PhGpuTexture *irradiance() const;
  PhGpuTexture *reflection() const;
  PhGpuSampler *sampler() const;
  uint32_t reflectionMipCount() const;
  bool isReady() const;

  // The light from all round, no finer than which side it comes from, for what
  // has no texture to bind. Read back when first asked after a change, which
  // waits for the GPU; with `live` it is of the change before, without waiting.
  // Turned and tinted by nobody yet.
  const PhLightAround &lightAround(bool live);

  void invalidate();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
