#include "core/PhUvPlacement.hpp"

#include "reflection/PhReflection.hpp"

#include <cmath>
#include <numbers>

std::array<float, 4> PhUvPlacement::axes() const {
  const float turn = rotation * std::numbers::pi_v<float> / 180.0f;
  const float c = std::cos(turn);
  const float s = std::sin(turn);
  return {c * scale.x(), s * scale.y(), -s * scale.x(), c * scale.y()};
}

PhVector2f PhUvPlacement::at(const PhVector2f &uv) const {
  const auto a = axes();
  return PhVector2f(a[0] * uv.x() + a[1] * uv.y() + offset.x(),
                    a[2] * uv.x() + a[3] * uv.y() + offset.y());
}

PH_REGISTRATION {
  PhType<PhUvPlacement>("UvPlacement")
      .module("Core")
      .constructor<>()
      .typeMeta(PhMeta::Description, "How a picture lies on a surface.")
      .property("scale", &PhUvPlacement::scale)
      .meta(PhMeta::Description, "How often the picture is there each way.")
      .property("offset", &PhUvPlacement::offset)
      .meta(PhMeta::Description,
            "Which place of the picture is where the surface's texture "
            "coordinates begin, from 0 to 1 to the right and down.")
      .property("rotation", &PhUvPlacement::rotation)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description, "How far the picture is turned, clockwise.")
      .property("uvSet", &PhUvPlacement::uvSet)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Description,
            "Which of the mesh's texture coordinates it goes by: 0 the first, "
            "1 the second.");

  PhEnum<PhPbrMap>("PbrMap")
      .module("Core")
      .value("BaseColor", PhPbrMap::BaseColor)
      .value("Normal", PhPbrMap::Normal)
      .value("EmissionColor", PhPbrMap::EmissionColor)
      .value("MetalnessRoughness", PhPbrMap::MetalnessRoughness)
      .value("GeometryOcclusion", PhPbrMap::GeometryOcclusion)
      .value("SpecularRoughnessAnisotropy",
             PhPbrMap::SpecularRoughnessAnisotropy)
      .value("FuzzColor", PhPbrMap::FuzzColor)
      .value("FuzzRoughness", PhPbrMap::FuzzRoughness)
      .value("CoatWeight", PhPbrMap::CoatWeight)
      .value("CoatRoughness", PhPbrMap::CoatRoughness)
      .value("CoatNormal", PhPbrMap::CoatNormal);

  PhType<PhMapPlacement>("MapPlacement")
      .module("Core")
      .constructor<>()
      .typeMeta(PhMeta::Description,
                "A map that lies another way than the rest of the material's.")
      .property("map", &PhMapPlacement::map)
      .property("placement", &PhMapPlacement::placement);
}
