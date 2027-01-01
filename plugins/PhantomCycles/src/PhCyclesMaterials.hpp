#pragma once

#include <render/PhSceneShot.hpp>

#include <map>
#include <memory>
#include <tuple>

#include <scene/scene.h>
#include <scene/shader.h>

// What the meshes of a scene are to have for a surface, by these names.
struct PhCyclesNames {
  static constexpr const char *Color = "ph_color"; // of the corners' own
  static constexpr const char *FirstUv = "ph_uv0";
  static constexpr const char *SecondUv = "ph_uv1";
  // Each with ".tangent" and ".tangent_sign" besides: along the picture of the
  // normal map, along the coat's, and the way the surface is brushed.
  static constexpr const char *Normal = "ph_normal";
  static constexpr const char *CoatNormal = "ph_coat";
  static constexpr const char *Brushed = "ph_brushed";
  static constexpr const char *Strand = "ph_strand"; // a hair's colour
};

// The shaders of a scene, each made once.
class PhCyclesMaterials {
public:
  PhCyclesMaterials(const PhSceneShot &shot, ccl::Scene &scene);

  // What a surface is made of that has colours of its own in its mesh, or in
  // where it is placed.
  ccl::Shader *surface(int which, bool hasVertexColors, bool hasPlaceColors);
  ccl::Shader *strands(const PhSceneShot::Strands &strands);
  // Of a box of 0 to 1 each way.
  ccl::Shader *smoke(const PhSceneShot::Smoke &smoke);
  // Of a light. `picture` may be none.
  ccl::Shader *light(const PhSceneShot::Map &picture);
  void sky();

private:
  const PhSceneShot &_shot;
  ccl::Scene &_scene;
  // How bright the depth of water is, for the colour it has there.
  ccl::float3 _intoWater;
  std::map<std::tuple<int, bool, bool>, ccl::Shader *> _surfaces;
  ccl::Shader *_plainLight = nullptr;
};

inline ccl::float3 phToCycles(const PhVector3f &vector) {
  return ccl::make_float3(vector.x(), vector.y(), vector.z());
}
inline ccl::float3 phToCycles(const PhColor &color) {
  return ccl::make_float3(color.r, color.g, color.b);
}
