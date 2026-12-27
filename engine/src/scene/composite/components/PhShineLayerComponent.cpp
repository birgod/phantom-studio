#include "scene/composite/components/PhShineLayerComponent.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayer.hpp"

#include <algorithm>
#include <cmath>

namespace {

constexpr float kMostIntensity = 100.0f;

} // namespace

PhShineLayerComponent::PhShineLayerComponent() = default;
PhShineLayerComponent::~PhShineLayerComponent() = default;

void PhShineLayerComponent::setProgress(float progress) {
  if (!std::isfinite(progress))
    return;
  progress = std::clamp(progress, 0.0f, 1.0f);
  if (_progress == progress)
    return;
  _progress = progress;
  notifyPropertyChanged("progress");
}
void PhShineLayerComponent::setColor(const PhColor &color) {
  if (_color == color)
    return;
  _color = color;
  notifyPropertyChanged("color");
}
void PhShineLayerComponent::setIntensity(float intensity) {
  if (!std::isfinite(intensity))
    return;
  intensity = std::clamp(intensity, 0.0f, kMostIntensity);
  if (_intensity == intensity)
    return;
  _intensity = intensity;
  notifyPropertyChanged("intensity");
}
void PhShineLayerComponent::setWidth(float width) {
  if (!std::isfinite(width))
    return;
  width = std::clamp(width, 0.0f, 1.0f);
  if (_width == width)
    return;
  _width = width;
  notifyPropertyChanged("width");
}
void PhShineLayerComponent::setSoftness(float softness) {
  if (!std::isfinite(softness))
    return;
  softness = std::clamp(softness, 0.0f, 1.0f);
  if (_softness == softness)
    return;
  _softness = softness;
  notifyPropertyChanged("softness");
}
void PhShineLayerComponent::setAngle(float degrees) {
  if (!std::isfinite(degrees) || _angle == degrees)
    return;
  _angle = degrees;
  notifyPropertyChanged("angle");
}
void PhShineLayerComponent::setDim(float dim) {
  if (!std::isfinite(dim))
    return;
  dim = std::clamp(dim, 0.0f, 1.0f);
  if (_dim == dim)
    return;
  _dim = dim;
  notifyPropertyChanged("dim");
}

bool PhShineLayerComponent::shines() const {
  return _progress > 0.0f && _progress < 1.0f &&
         ((_intensity > 0.0f && _color.a > 0.0f && _width > 0.0f) ||
          _dim > 0.0f);
}

bool PhShineLayerComponent::drawsAsOne() const {
  // The opacity of a layer with others in it is theirs only in one picture:
  // that must not come and go.
  const PhLayer *on = layer();
  return shines() || (on && (on->childCount() > 0 || on->opacity() < 1.0f));
}

PH_REGISTRATION {
  using Shine = PhShineLayerComponent;
  PhType<Shine>("ShineLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::Label, "Shine")
      .typeMeta(PhMeta::Description,
                "Has a band of light go over this layer and all the layers in "
                "it, as one picture. Put keys on its progress. Not for a "
                "canvas.")
      .property("progress", &Shine::progress, &Shine::setProgress)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "0 is right before the layer, and 1 right behind it: there is no "
            "light on it at either. Put keys on this.")
      .property("color", &Shine::color, &Shine::setColor)
      .meta(PhMeta::Description,
            "The colour of the light. Its alpha is how much there is of it.")
      .property("intensity", &Shine::intensity, &Shine::setIntensity)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, kMostIntensity)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How much light is added. In an HDR scene it goes past white.")
      .property("width", &Shine::width, &Shine::setWidth)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How wide the band is, 1 being all of its way.")
      .property("softness", &Shine::softness, &Shine::setSoftness)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How much of the band is its edges: 0 is a sharp stripe.")
      .property("angle", &Shine::angle, &Shine::setAngle)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Step, 1.0)
      .meta(PhMeta::Description,
            "Which way it goes: 0 to the right, 90 up. It is turned with the "
            "layer.")
      .property("dim", &Shine::dim, &Shine::setDim)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How much darker the layer is beside the band while that goes over "
            "it: light on something white is seen by that alone.");
}
