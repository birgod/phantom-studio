#pragma once

#include "PhAABB.hpp"
#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhEnvironmentMap.hpp"
#include "PhMatrix.hpp"
#include "PhShadowAtlas.hpp"
#include "PhVector.hpp"
#include <cstdint>
#include <vector>

enum class PhLightKind : int32_t {
  Directional = 0,
  Point = 1,
  Spot = 2,
  // A projector: a rectangular frustum rather than a cone, and the only kind
  // that carries an image.
  Projector = 3
};

// A light as the renderer sees it: world space, resolved from the component and
// its node once per view. Nothing here refers back to the scene, so materials
// can read it across the resource boundary.
struct PhLightRenderData {
  PhLightKind kind = PhLightKind::Directional;
  // The way the light travels: the node's forward (+Z) axis, normalized.
  PhVector3f direction = PhVector3f(0.0f, 0.0f, 1.0f);
  PhVector3f position = PhVector3f(0.0f, 0.0f, 0.0f);
  PhColor color = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  // Relative radiance multiplier. Point and spot lights additionally fall off
  // as 1/d^2 and are windowed to nothing at `range`; a directional light
  // ignores both position and range.
  float intensity = 1.0f;
  float range = 10.0f;
  // Spot cone as cosines, so the shader compares a dot product directly.
  float cosOuter = 0.7071f;
  float cosInner = 0.8660f;

  // World -> this source's clip space. Only a Projector uses it to decide what
  // it covers -- a rectangle is not expressible as a pair of cone angles. It is
  // the same matrix the source's depth map is rendered with.
  PhMatrix4f frustum = PhMatrix4f::Identity();

  // The image this source projects, as a tile of the scene's cookie atlas:
  // xy = origin in uv, z = extent. Set only once the image is actually in the
  // atlas, so a source whose texture is not ready yet emits plain light rather
  // than sampling whatever else is in that corner.
  bool hasCookie = false;
  PhVector3f cookieTile = PhVector3f(0.0f, 0.0f, 1.0f);

  // Shadows. Set only once a depth map has actually been rendered for this
  // light, so a light that asked for shadows but could not get a tile simply
  // lights without them rather than sampling a stale one.
  bool castsShadows = false;
  // World -> this light's clip space, for looking the surface up in its map.
  PhMatrix4f shadowViewProjection = PhMatrix4f::Identity();
  // The light's tile within the shadow atlas, in uv: xy = origin, z = extent.
  PhVector3f shadowTile = PhVector3f(0.0f, 0.0f, 1.0f);
};

// Everything a frame is lit by. Collected once per view and handed to every
// material through PhMaterialRenderContext.
struct PhFrameLighting {
  // Forward rendering caps how many lights one draw can reach; the collector
  // keeps the first MaxLights it meets in document order.
  static constexpr size_t MaxLights = 8;

  std::vector<PhLightRenderData> lights;
  PhColor ambient = PhColor(0.0f, 0.0f, 0.0f, 1.0f);
  // The scene environment, when one is present and resident. Owned by the
  // component; borrowed for the length of the frame. Null means the flat
  // `ambient` is all the indirect light there is.
  const PhEnvironmentRenderData *environment = nullptr;
  // The atlas holding every shadow map this frame, or null when nothing casts.
  PhGpuTexture *shadowAtlas = nullptr;
  PhGpuSampler *shadowSampler = nullptr;
  // The atlas holding every projected image this frame. Never null while the
  // surface shaders run: they declare the sampler unconditionally, so a scene
  // with no cookies binds a blank one.
  PhGpuTexture *cookieAtlas = nullptr;
  PhGpuSampler *cookieSampler = nullptr;
  // One texel of the atlas, in uv, for the filter kernel to step by.
  float shadowTexelSize = 0.0f;
};

// std140 layout of the fragment LightBlock, shared by every built-in surface
// shader (see shader/lighting.hlsli). Packed once here rather than in each
// material, so the layout and the shader stay in one correspondence.
struct PhLightUniformBlock {
  float positionRange[PhFrameLighting::MaxLights][4];
  float directionKind[PhFrameLighting::MaxLights][4];
  float colorIntensity[PhFrameLighting::MaxLights][4];
  float spot[PhFrameLighting::MaxLights][4];
  float ambient[4];
  int32_t count[4];
  // x=lightingIntensity, y=rotation (radians), z=reflection mip count,
  // w=1 when an environment is bound
  float environment[4];
  float environmentTint[4];
  // Per light: world -> its clip space, and the tile it occupies.
  float shadowViewProjection[PhFrameLighting::MaxLights][16];
  // xy = tile origin in uv, z = tile extent, w = 1 when the light casts.
  float shadowTile[PhFrameLighting::MaxLights][4];
  // x = one atlas texel in uv.
  float shadowParams[4];
  // Per source: world -> its clip space, for the ones whose shape is a frustum.
  float frustum[PhFrameLighting::MaxLights][16];
  // xy = cookie tile origin in uv, z = extent, w = 1 when an image is bound.
  float cookieTile[PhFrameLighting::MaxLights][4];
};
static_assert(sizeof(PhLightUniformBlock) == 1872,
              "PhLightUniformBlock must match LightBlock in lighting.hlsli");

// Where a source looks from, and how far, expressed as world -> clip: the
// matrix its depth map is rendered with, and the one the shading looks the
// surface back up in.
//
// `bounds` is the scene's extent, which a directional light needs because it
// has no position of its own to derive a projection from. Returns false when no
// sensible projection exists.
PH_API bool phLightViewProjection(const PhLightRenderData &light,
                                  const PhAABB &bounds, PhMatrix4f &out);

// Fill `out` from `lighting`. A null `lighting` yields the same block a scene
// with no lights and no ambient would: materials need no separate branch.
PH_API void phPackLighting(const PhFrameLighting *lighting,
                           PhLightUniformBlock &out);
