#include "scene/3d/components/PhFogComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>

namespace {
constexpr float kFar = 1e6f;
}

void PhFogComponent3d::set(float &held, float value, float least, float most,
                           const char *name) {
  value = std::clamp(value, least, most);
  if (held == value)
    return;
  held = value;
  notifyPropertyChanged(name);
}

void PhFogComponent3d::setDensity(float density) {
  set(_settings.density, density, 0.0f, kFar, "density");
}
void PhFogComponent3d::setHeight(float height) {
  set(_settings.height, height, -kFar, kFar, "height");
}
void PhFogComponent3d::setFalloff(float falloff) {
  set(_settings.falloff, falloff, 0.0f, kFar, "falloff");
}
void PhFogComponent3d::setStartDistance(float metres) {
  set(_settings.start, metres, 0.0f, kFar, "startDistance");
}
void PhFogComponent3d::setEndDistance(float metres) {
  set(_settings.end, metres, 0.0f, kFar, "endDistance");
}
void PhFogComponent3d::setMaxOpacity(float opacity) {
  set(_settings.most, opacity, 0.0f, 1.0f, "maxOpacity");
}
void PhFogComponent3d::setEnvironment(float amount) {
  set(_settings.environment, amount, 0.0f, 1.0f, "environment");
}
void PhFogComponent3d::setBrightness(float brightness) {
  set(_settings.brightness, brightness, 0.0f, kFar, "brightness");
}
void PhFogComponent3d::setSky(float amount) {
  set(_settings.sky, amount, 0.0f, 1.0f, "sky");
}
void PhFogComponent3d::setShafts(float amount) {
  set(_settings.shafts, amount, 0.0f, kFar, "shafts");
}
void PhFogComponent3d::setShaftFocus(float focus) {
  set(_settings.shaftFocus, focus, 0.0f, 0.95f, "shaftFocus");
}
void PhFogComponent3d::setShaftDistance(float metres) {
  set(_settings.shaftDistance, metres, 0.0f, kFar, "shaftDistance");
}

void PhFogComponent3d::setColor(const PhColor &color) {
  if (_settings.color == color)
    return;
  _settings.color = color;
  notifyPropertyChanged("color");
}

PhFogSettings PhFogComponent3d::settings() const {
  PhFogSettings settings = _settings;
  if (node())
    settings.height += node()->worldMatrix()(1, 3);
  return settings;
}

PH_REGISTRATION {
  PhType<PhFogComponent3d>("FogComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::NodePreset, "Fog")
      .typeMeta(PhMeta::PresetCategory, "Rendering")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Description,
                "Air that hides what is far, in every view of the scene. The "
                "first one in the scene is used.")
      .property("density", &PhFogComponent3d::density,
                &PhFogComponent3d::setDensity)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.005)
      .meta(PhMeta::Decimals, 4)
      .meta(PhMeta::Unit, "/m")
      .meta(PhMeta::Description,
            "How thick it is: 0.02 hides two thirds of what is 50 m away. 0 "
            "is none.")
      .property("height", &PhFogComponent3d::height,
                &PhFogComponent3d::setHeight)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How far above its node it is as thick everywhere; above that it "
            "thins out by Falloff.")
      .property("falloff", &PhFogComponent3d::falloff,
                &PhFogComponent3d::setFalloff)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Unit, "/m")
      .meta(PhMeta::Description,
            "How quickly it thins out above Height: 1 leaves a third of it a "
            "metre up. 0 is as thick at any height.")
      .property("startDistance", &PhFogComponent3d::startDistance,
                &PhFogComponent3d::setStartDistance)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.5)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "How far from the camera it begins.")
      .property("endDistance", &PhFogComponent3d::endDistance,
                &PhFogComponent3d::setEndDistance)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 1)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How far from the camera it ends: what is further away is hidden "
            "no more than what is there. 0 is nowhere.")
      .property("maxOpacity", &PhFogComponent3d::maxOpacity,
                &PhFogComponent3d::setMaxOpacity)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "How much it hides at the most, however far away: less than 1 "
            "leaves the furthest things seen through it.")
      .property("color", &PhFogComponent3d::color, &PhFogComponent3d::setColor)
      .meta(PhMeta::Description, "What is seen where it hides everything.")
      .property("brightness", &PhFogComponent3d::brightness,
                &PhFogComponent3d::setBrightness)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description, "A factor on its colour's light.")
      .property("environment", &PhFogComponent3d::environment,
                &PhFogComponent3d::setEnvironment)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "How much of its light is the environment's instead of its "
            "colour's, from the side one looks to: a far hill goes over into "
            "the sky behind it. 0 is its colour alone.")
      .property("sky", &PhFogComponent3d::sky, &PhFogComponent3d::setSky)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "How much of it covers the background. 0 leaves a sky clear, and "
            "a transparent background so.")
      .property("shafts", &PhFogComponent3d::shafts,
                &PhFogComponent3d::setShafts)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "How brightly the light of lamps and projectors shows in it, with "
            "the shadows of what stands in the way. Only of those that cast "
            "shadows. 0 is none, and costs nothing.")
      .property("shaftFocus", &PhFogComponent3d::shaftFocus,
                &PhFogComponent3d::setShaftFocus)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 0.95)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "0 is as bright from any side; the more, the brighter they are "
            "looking towards the light.")
      .property("shaftDistance", &PhFogComponent3d::shaftDistance,
                &PhFogComponent3d::setShaftDistance)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 1)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How far from the camera they are looked for. The shorter, the "
            "finer they are drawn.");
}
