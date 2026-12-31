#include "scene/3d/components/PhBloomComponent3d.hpp"

#include "asset/PhAssetMeta.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>

PhBloomComponent3d::PhBloomComponent3d() = default;
PhBloomComponent3d::~PhBloomComponent3d() = default;

void PhBloomComponent3d::setIntensity(float intensity) {
  intensity = std::max(intensity, 0.0f);
  if (_settings.intensity == intensity)
    return;
  _settings.intensity = intensity;
  notifyPropertyChanged("intensity");
}

void PhBloomComponent3d::setThreshold(float threshold) {
  threshold = std::max(threshold, 0.0f);
  if (_settings.threshold == threshold)
    return;
  _settings.threshold = threshold;
  notifyPropertyChanged("threshold");
}

void PhBloomComponent3d::setSoftKnee(float softKnee) {
  softKnee = std::clamp(softKnee, 0.0f, 1.0f);
  if (_settings.softKnee == softKnee)
    return;
  _settings.softKnee = softKnee;
  notifyPropertyChanged("softKnee");
}

void PhBloomComponent3d::setRadius(float radius) {
  radius = std::clamp(radius, 0.0f, 1.0f);
  if (_settings.radius == radius)
    return;
  _settings.radius = radius;
  notifyPropertyChanged("radius");
}

void PhBloomComponent3d::setTint(const PhColor &tint) {
  if (_settings.tint == tint)
    return;
  _settings.tint = tint;
  notifyPropertyChanged("tint");
}

void PhBloomComponent3d::setFlare(float v) {
  set(&PhBloomSettings::flare, std::max(v, 0.0f), "flare");
}
void PhBloomComponent3d::setFlareGhosts(int v) {
  set(&PhBloomSettings::flareGhosts, std::clamp(v, 0, 8), "flareGhosts");
}
void PhBloomComponent3d::setFlareSpacing(float v) {
  set(&PhBloomSettings::flareSpacing, std::clamp(v, 0.0f, 1.0f),
      "flareSpacing");
}
void PhBloomComponent3d::setFlareHalo(float v) {
  set(&PhBloomSettings::flareHalo, std::clamp(v, 0.0f, 1.0f), "flareHalo");
}
void PhBloomComponent3d::setStreaks(float v) {
  set(&PhBloomSettings::streaks, std::max(v, 0.0f), "streaks");
}
void PhBloomComponent3d::setStreakCount(int v) {
  set(&PhBloomSettings::streakCount, std::clamp(v, 1, 4), "streakCount");
}
void PhBloomComponent3d::setStreakAngle(float v) {
  set(&PhBloomSettings::streakAngle, v, "streakAngle");
}
void PhBloomComponent3d::setStreakLength(float v) {
  set(&PhBloomSettings::streakLength, std::clamp(v, 0.01f, 2.0f),
      "streakLength");
}
void PhBloomComponent3d::setDirtStrength(float v) {
  set(&PhBloomSettings::dirtStrength, std::max(v, 0.0f), "dirtStrength");
}

void PhBloomComponent3d::setDirt(PhRef<PhTextureResource> texture) {
  if (_dirt.shared() == texture.shared())
    return;
  _dirt = texture.shared();
  notifyPropertyChanged("dirt");
}

PhRef<PhTextureResource> PhBloomComponent3d::dirt() const {
  return _dirt.shared();
}

void PhBloomComponent3d::addTo(PhPostEffects &effects) const {
  if (effects.bloom)
    return;
  effects.bloom = _settings;
  effects.bloom->dirt = _dirt.shared();
}

PH_REGISTRATION {
  PhType<PhBloomComponent3d>("BloomComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhPostEffect3d>()
      .typeMeta(PhMeta::NodePreset, "Bloom")
      .typeMeta(PhMeta::PresetCategory, "Rendering")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Description,
                "Light spilling out of what is brighter than white, in every "
                "view of the scene. The first one in the scene is used.")
      .property("intensity", &PhBloomComponent3d::intensity,
                &PhBloomComponent3d::setIntensity)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 2)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description, "How much light is added; 0 is none.")
      .property("threshold", &PhBloomComponent3d::threshold,
                &PhBloomComponent3d::setThreshold)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 4)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "The brightness it starts at, after exposure. 1 is white: below "
            "it, ordinary surfaces glow too.")
      .property("softKnee", &PhBloomComponent3d::softKnee,
                &PhBloomComponent3d::setSoftKnee)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "How gradually it starts around the threshold.")
      .property("radius", &PhBloomComponent3d::radius,
                &PhBloomComponent3d::setRadius)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "How far it reaches, as a share of the picture: the same at any "
            "resolution.")
      .property("tint", &PhBloomComponent3d::tint, &PhBloomComponent3d::setTint)
      .meta(PhMeta::Description, "The colour of the light added.")
      .property("flare", &PhBloomComponent3d::flare,
                &PhBloomComponent3d::setFlare)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 2)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "How brightly the lens mirrors bright things within itself: ghosts "
            "across the picture's middle, and a ring. 0 is none. Not in a "
            "panorama.")
      .property("flareGhosts", &PhBloomComponent3d::flareGhosts,
                &PhBloomComponent3d::setFlareGhosts)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 8)
      .meta(PhMeta::Description, "How many ghosts there are of each light.")
      .property("flareSpacing", &PhBloomComponent3d::flareSpacing,
                &PhBloomComponent3d::setFlareSpacing)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description, "How far apart the ghosts are.")
      .property("flareHalo", &PhBloomComponent3d::flareHalo,
                &PhBloomComponent3d::setFlareHalo)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description, "The ring's radius, as a share of the "
                                 "picture's height. 0 is no ring.")
      .property("streaks", &PhBloomComponent3d::streaks,
                &PhBloomComponent3d::setStreaks)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 2)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description, "How bright the rays are that start at every "
                                 "bright point. 0 is none. Not in a panorama.")
      .property("streakCount", &PhBloomComponent3d::streakCount,
                &PhBloomComponent3d::setStreakCount)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 4)
      .meta(PhMeta::Description,
            "How many lines go through a point: 1 is an anamorphic lens's, 2 a "
            "cross, 3 a star of six.")
      .property("streakAngle", &PhBloomComponent3d::streakAngle,
                &PhBloomComponent3d::setStreakAngle)
      .meta(PhMeta::Min, -90)
      .meta(PhMeta::Max, 90)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description,
            "How far the first of them is turned up from level.")
      .property("streakLength", &PhBloomComponent3d::streakLength,
                &PhBloomComponent3d::setStreakLength)
      .meta(PhMeta::Min, 0.01)
      .meta(PhMeta::Max, 2)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "How long a ray is, as a share of the picture's height.")
      .property("dirt", &PhBloomComponent3d::dirt, &PhBloomComponent3d::setDirt)
      .meta(PhMeta::PictureUse, "Color")
      .meta(PhMeta::Description,
            "A picture of dust and smears on the lens: they light up where "
            "the glow, the flares and the rays are.")
      .property("dirtStrength", &PhBloomComponent3d::dirtStrength,
                &PhBloomComponent3d::setDirtStrength)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 10)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description, "How much they do.");
}
