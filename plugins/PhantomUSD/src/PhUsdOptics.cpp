#include "PhUsdOptics.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <set>
#include <string>
#include <vector>

#include <pxr/base/gf/camera.h>
#include <pxr/usd/usdGeom/camera.h>
#include <pxr/usd/usdGeom/tokens.h>
#include <pxr/usd/usdGeom/xformable.h>
#include <pxr/usd/usdLux/blackbody.h>
#include <pxr/usd/usdLux/cylinderLight.h>
#include <pxr/usd/usdLux/diskLight.h>
#include <pxr/usd/usdLux/distantLight.h>
#include <pxr/usd/usdLux/lightAPI.h>
#include <pxr/usd/usdLux/rectLight.h>
#include <pxr/usd/usdLux/shadowAPI.h>
#include <pxr/usd/usdLux/shapingAPI.h>
#include <pxr/usd/usdLux/sphereLight.h>

using namespace pxr;

namespace {

constexpr double kPi = std::numbers::pi;

template <typename Value>
Value valueOf(const UsdAttribute &attribute, UsdTimeCode time,
              Value otherwise) {
  attribute.Get(&otherwise, time);
  return otherwise;
}

double numberOf(const UsdAttribute &attribute, UsdTimeCode time) {
  return valueOf<float>(attribute, time, 0.0f);
}

} // namespace

std::optional<Ph3dDecodeCamera>
phUsdCamera(const UsdPrim &prim, UsdTimeCode time, const PhUsdFrame &frame) {
  const UsdGeomCamera schema(prim);
  const GfCamera from = schema.GetCamera(time);
  const float width = from.GetHorizontalAperture();
  const float height = from.GetVerticalAperture();
  if (from.GetProjection() != GfCamera::Perspective || width <= 0.0f ||
      height <= 0.0f || from.GetFocalLength() <= 0.0f)
    return std::nullopt;

  Ph3dDecodeCamera camera;
  camera.fieldOfView = from.GetFieldOfView(GfCamera::FOVVertical);
  camera.aspectRatio = width / height;
  camera.lensShift =
      PhVector2f(2.0f * from.GetHorizontalApertureOffset() / width,
                 2.0f * from.GetVerticalApertureOffset() / height);
  // USD's own planes, from one unit to a million, are nobody's choice.
  if (schema.GetClippingRangeAttr().HasAuthoredValue()) {
    const float unit = static_cast<float>(frame.scale());
    const GfRange1f planes = from.GetClippingRange();
    camera.nearPlane = std::max(planes.GetMin() * unit, 0.001f);
    camera.farPlane = std::max(planes.GetMax() * unit, camera.nearPlane * 2.0f);
  }
  return camera;
}

std::optional<Ph3dDecodeLight> phUsdLight(const UsdPrim &prim, UsdTimeCode time,
                                          const PhUsdFrame &frame) {
  using Kind = Ph3dDecodeLight::Kind;
  const UsdLuxLightAPI schema(prim);
  const bool normalized = valueOf(schema.GetNormalizeAttr(), time, false);

  // The prim's scale sizes what shines.
  const GfMatrix4d world =
      UsdGeomXformable(prim).ComputeLocalToWorldTransform(time);
  const auto along = [&](int axis) {
    return GfVec3d(world[axis][0], world[axis][1], world[axis][2]).GetLength();
  };
  const double overall = (along(0) + along(1) + along(2)) / 3.0;

  // Both in the stage's unit squared: the surface that shines, and what it
  // looks like from afar.
  double surface = 1.0;
  double seen = 1.0;
  Ph3dDecodeLight light;
  // One flat face, dimmer the more it is seen from the side.
  const auto flat = [&](Kind kind, double width, double height) {
    light.kind = kind;
    light.size = PhVector2f(static_cast<float>(width * frame.scale()),
                            static_cast<float>(height * frame.scale()));
    surface = seen = width * along(0) * height * along(1) *
                     (kind == Kind::Disk ? kPi / 4.0 : 1.0);
  };
  if (const UsdLuxDistantLight distant(prim); distant) {
    light.kind = Kind::Directional;
    const double angle = std::clamp(
        numberOf(distant.GetAngleAttr(), time) * kPi / 360.0, 0.0, kPi);
    // As much of the sky as it fills, by how much of it faces what it lights.
    const double sine = std::sin(std::min(angle, kPi / 2.0));
    surface = seen = angle > 0.0 ? kPi * sine * sine : 1.0;
    if (angle > kPi / 2.0)
      surface = (2.0 - std::pow(std::sin(angle), 2.0)) * kPi;
  } else if (const UsdLuxSphereLight sphere(prim); sphere) {
    const double radius = numberOf(sphere.GetRadiusAttr(), time) * overall;
    seen = kPi * radius * radius;
    surface = 4.0 * seen;
    // Of a sphere without a size nothing but what it sends out is known.
    if (radius <= 0.0) {
      surface = 4.0;
      seen = 1.0;
    }
  } else if (const UsdLuxCylinderLight cylinder(prim); cylinder) {
    const double radius =
        numberOf(cylinder.GetRadiusAttr(), time) * (along(1) + along(2)) / 2.0;
    const double length = numberOf(cylinder.GetLengthAttr(), time) * along(0);
    seen = 2.0 * radius * length;
    surface = kPi * seen;
  } else if (const UsdLuxRectLight rect(prim); rect) {
    flat(Kind::Rectangle, numberOf(rect.GetWidthAttr(), time),
         numberOf(rect.GetHeightAttr(), time));
  } else if (const UsdLuxDiskLight disk(prim); disk) {
    const double across = 2.0 * numberOf(disk.GetRadiusAttr(), time);
    flat(Kind::Disk, across, across);
  } else {
    return std::nullopt;
  }

  double power = numberOf(schema.GetIntensityAttr(), time) *
                 std::exp2(numberOf(schema.GetExposureAttr(), time)) * seen;
  if (normalized)
    power = surface > 0.0 ? power / surface : 0.0;
  if (light.kind != Kind::Directional)
    power *= frame.scale() * frame.scale();

  GfVec3f color = valueOf(schema.GetColorAttr(), time, GfVec3f(1.0f));
  if (valueOf(schema.GetEnableColorTemperatureAttr(), time, false))
    color = GfCompMult(color,
                       UsdLuxBlackbodyTemperatureAsRgb(static_cast<float>(
                           numberOf(schema.GetColorTemperatureAttr(), time))));
  // A colour brighter than white is a brighter light.
  const float brightest = std::max({color[0], color[1], color[2]});
  if (brightest > 1.0f) {
    color /= brightest;
    power *= brightest;
  }
  light.color = PhColor(color[0], color[1], color[2], 1.0f);
  light.intensity = static_cast<float>(power);
  // To where next to nothing of it is left.
  constexpr double kNothing = 0.01;
  light.range = static_cast<float>(
      std::clamp(std::sqrt(std::max(power, 0.0) / kNothing), 1.0, 1000.0));

  float cone = 90.0f;
  float softness = 0.0f;
  if (prim.HasAPI<UsdLuxShapingAPI>()) {
    const UsdLuxShapingAPI shaping(prim);
    cone = valueOf(shaping.GetShapingConeAngleAttr(), time, cone);
    softness = std::clamp(
        valueOf(shaping.GetShapingConeSoftnessAttr(), time, softness), 0.0f,
        1.0f);
  }
  // Only a light without a size has a cone.
  constexpr float kWidest = 89.9f;
  if (light.kind != Kind::Directional && cone < 90.0f) {
    light.kind = Kind::Spot;
    light.spotAngle = std::clamp(cone, 0.1f, kWidest);
    light.innerSpotAngle = light.spotAngle * (1.0f - softness);
  }

  // The widest cones have no one map of their shadows.
  light.castShadows = light.kind != Kind::Spot || light.spotAngle < 80.0f;
  if (prim.HasAPI<UsdLuxShadowAPI>())
    light.castShadows &=
        valueOf(UsdLuxShadowAPI(prim).GetShadowEnableAttr(), time, true);
  return light;
}

std::vector<double> phUsdLensSamples(const UsdPrim &prim) {
  const UsdGeomCamera camera(prim);
  std::set<double> all;
  for (const UsdAttribute &attribute :
       {camera.GetFocalLengthAttr(), camera.GetVerticalApertureAttr()}) {
    std::vector<double> times;
    attribute.GetTimeSamples(&times);
    all.insert(times.begin(), times.end());
  }
  return {all.begin(), all.end()};
}

bool phUsdOpticsMove(const UsdPrim &prim) {
  return std::ranges::any_of(
      prim.GetAuthoredAttributes(), [](const UsdAttribute &attribute) {
        const std::string &name = attribute.GetName().GetString();
        return (name.starts_with("inputs:") ||
                attribute.GetName() == UsdGeomTokens->clippingRange ||
                name.ends_with("ApertureOffset")) &&
               attribute.ValueMightBeTimeVarying();
      });
}
