#pragma once

#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <array>

// How a picture lies on a surface: a point of the surface shows the picture at
// its texture coordinates scaled, then turned, then moved. The coordinates
// count from the picture's top left, so scaled by two it is there twice, and
// turned it goes round that corner. glTF's KHR_texture_transform.
struct PH_API PhUvPlacement {
  PhVector2f scale = PhVector2f(1.0f, 1.0f);
  PhVector2f offset = PhVector2f(0.0f, 0.0f);
  float rotation = 0.0f; // degrees, the picture's clockwise
  // Which of the mesh's texture coordinates: 0 the ones of its vertices, 1
  // PhMesh3d::secondTexCoords.
  int uvSet = 0;

  // The two rows the coordinates are multiplied with before the offset.
  std::array<float, 4> axes() const;
  PhVector2f at(const PhVector2f &uv) const;

  bool operator==(const PhUvPlacement &) const = default;
};

// The maps of a PBR material, in the order surface.frag.hlsl has them.
enum class PhPbrMap {
  BaseColor,
  Normal,
  EmissionColor,
  MetalnessRoughness,
  GeometryOcclusion,
  SpecularRoughnessAnisotropy,
  FuzzColor,
  FuzzRoughness,
  CoatWeight,
  CoatRoughness,
  CoatNormal,
};
inline constexpr size_t kPhPbrMaps = 11;

// One of them that lies another way than the rest of the material's.
struct PhMapPlacement {
  PhPbrMap map = PhPbrMap::BaseColor;
  PhUvPlacement placement;

  bool operator==(const PhMapPlacement &) const = default;
};
