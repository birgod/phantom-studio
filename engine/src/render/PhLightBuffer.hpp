#pragma once

#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhLighting3d.hpp"

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

class PhGpuBuffer;

// The room a light's reach takes up: nothing out of it is lit. A negative
// radius is all there is.
struct PhLightReach {
  PhVector3f middle{0.0f, 0.0f, 0.0f};
  float radius = -1.0f;
};
PH_API PhLightReach phLightReach(const PhLightRenderData &light);

// What the shaders read of a light (lighting.hlsli's phLightAt).
struct PhPackedLight {
  float positionRange[4];
  float directionKind[4];
  float colorIntensity[4];
  float spot[4];
  // World -> its clip space, and the tile it occupies: xy = origin in uv,
  // z = extent, w = 1 when the light casts.
  float shadowViewProjection[16];
  float shadowTile[4];
  // World -> its clip space, for the ones whose shape is a frustum.
  float frustum[16];
  // xy = cookie tile origin in uv, z = extent, w = 1 when an image is bound
  // (2 when it is linear light already).
  float cookieTile[4];
  // A projector's lens bend (PhProjectorLensBend): the frame (zero width when
  // it does not bend), the pixel mapping, and the coefficients in two.
  float bendFrame[4];
  float bendPixel[4];
  float bendRadial[4];
  float bendRational[4];
  // The smoke in its way (PhSmokeTile): xy = its origin in uv, z = the extent
  // of a view, w = how many are side by side; then where it begins, 1 by how
  // far it goes on, and half a pixel.
  float smokeTile[4];
  float smokeReach[4];
  // The particles there, as the first of these (PhParticleShadows).
  float particleTile[4];
};
static_assert(sizeof(PhPackedLight) == 336,
              "PhPackedLight must match PH_LIGHT_BYTES in lighting.hlsli");

PH_API PhPackedLight phPackLight(const PhLightRenderData &light);

// Into which of its columns, rows and depths of a view each light comes: a bit
// each, in this order, `Parts` of each kind and PhLightMask of each part. A
// place is lit by no other than those in all three of the ones it is in, so a
// shader looks at a handful of many lights.
class PH_API PhLightGrid {
public:
  static constexpr uint32_t Parts = 64;

  PhLightGrid() = default;
  // As seen by `viewProjection`, with or without perspective.
  PhLightGrid(std::span<const PhLightRenderData> lights,
              const PhMatrix4f &viewProjection);

  const PhLightGridView &view() const { return _view; }
  std::span<const PhLightMask> masks() const { return _masks; }

  // Those that may reach a place, as the shader finds them; all out of the
  // picture.
  PhLightMask at(const PhVector3f &place) const;

private:
  PhLightGridView _view;
  std::vector<PhLightMask> _masks;
};

// The lights of a view, for all that is drawn in it.
class PH_API PhLightBuffer {
public:
  PhLightBuffer();
  ~PhLightBuffer();

  PhLightBuffer(const PhLightBuffer &) = delete;
  PhLightBuffer &operator=(const PhLightBuffer &) = delete;

  // Has the GPU told of `lighting.lights`, and `lighting` where they are. Not
  // more than PhFrameLighting::MaxLights. Without a `viewProjection` every
  // place asks every light. What was drawn by the last ones keeps them.
  bool fill(PhFrameLighting &lighting,
            const PhMatrix4f *viewProjection = nullptr);

  // What is bound where there are none: a shader declares it all the same.
  static PhGpuBuffer *none();

private:
  std::unique_ptr<PhGpuBuffer> _buffer;
};
