#include "scene/3d/components/PhBloomComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>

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

void PhBloomComponent3d::addTo(PhPostEffects &effects) const {
  if (!effects.bloom)
    effects.bloom = _settings;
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
      .meta(PhMeta::Description, "The colour of the light added.");
}
