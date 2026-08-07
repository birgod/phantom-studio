#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhEnvironmentMap.hpp"
#include "PhVector.hpp"
#include <cstdint>
#include <vector>

enum class PhLightKind : int32_t { Directional = 0, Point = 1, Spot = 2 };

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
};
static_assert(sizeof(PhLightUniformBlock) == 576,
              "PhLightUniformBlock must match LightBlock in lighting.hlsli");

// Fill `out` from `lighting`. A null `lighting` yields the same block a scene
// with no lights and no ambient would: materials need no separate branch.
PH_API void phPackLighting(const PhFrameLighting *lighting,
                           PhLightUniformBlock &out);
