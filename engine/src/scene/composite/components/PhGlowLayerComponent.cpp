#include "scene/composite/components/PhGlowLayerComponent.hpp"

#include "gpu/PhGpuCommandBuffer.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhBloom.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhLayerRenderTarget.hpp"

#include <algorithm>

struct PhGlowLayerComponent::Impl {
  PhBloomSettings settings{.threshold = 0.6f};
  // The canvas without its glow.
  PhLayerRenderTarget drawn;
  std::unique_ptr<PhBloom> bloom;
};

PhGlowLayerComponent::PhGlowLayerComponent()
    : _impl(std::make_unique<Impl>()) {}
PhGlowLayerComponent::~PhGlowLayerComponent() = default;

float PhGlowLayerComponent::intensity() const {
  return _impl->settings.intensity;
}
float PhGlowLayerComponent::threshold() const {
  return _impl->settings.threshold;
}
float PhGlowLayerComponent::softKnee() const {
  return _impl->settings.softKnee;
}
float PhGlowLayerComponent::radius() const { return _impl->settings.radius; }
PhColor PhGlowLayerComponent::tint() const { return _impl->settings.tint; }

void PhGlowLayerComponent::setIntensity(float intensity) {
  intensity = std::max(intensity, 0.0f);
  if (_impl->settings.intensity == intensity)
    return;
  _impl->settings.intensity = intensity;
  notifyPropertyChanged("intensity");
}

void PhGlowLayerComponent::setThreshold(float threshold) {
  threshold = std::max(threshold, 0.0f);
  if (_impl->settings.threshold == threshold)
    return;
  _impl->settings.threshold = threshold;
  notifyPropertyChanged("threshold");
}

void PhGlowLayerComponent::setSoftKnee(float softKnee) {
  softKnee = std::clamp(softKnee, 0.0f, 1.0f);
  if (_impl->settings.softKnee == softKnee)
    return;
  _impl->settings.softKnee = softKnee;
  notifyPropertyChanged("softKnee");
}

void PhGlowLayerComponent::setRadius(float radius) {
  radius = std::clamp(radius, 0.0f, 1.0f);
  if (_impl->settings.radius == radius)
    return;
  _impl->settings.radius = radius;
  notifyPropertyChanged("radius");
}

void PhGlowLayerComponent::setTint(const PhColor &tint) {
  if (_impl->settings.tint == tint)
    return;
  _impl->settings.tint = tint;
  notifyPropertyChanged("tint");
}

bool PhGlowLayerComponent::glows() const {
  return _impl->settings.intensity > 0.0f;
}

bool PhGlowLayerComponent::render(PhGpuCommandBuffer &cb, const PhLayer &frame,
                                  const std::vector<PhLayer *> &nodes,
                                  const PhColor &background,
                                  PhLayerRenderTarget &target) {
  if (!target.texture() ||
      !_impl->drawn.ensure(target.width(), target.height(), /*mipmaps=*/false,
                           background, target.format()) ||
      !_impl->drawn.render(cb, frame, nodes))
    return false;
  if (!_impl->bloom)
    _impl->bloom = std::make_unique<PhBloom>();
  if (!_impl->bloom->apply(cb, *_impl->drawn.texture(), *target.texture(),
                           _impl->settings))
    return false;
  if (target.texture()->mipLevels() > 1)
    cb.generateMipmaps(*target.texture());
  return true;
}

void PhGlowLayerComponent::onStop() {
  PhLayerComponent::onStop();
  _impl->drawn.reset();
  _impl->bloom.reset();
}

PH_REGISTRATION {
  PhType<PhGlowLayerComponent>("GlowLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::RequiresComponents, "CanvasLayerComponent")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Description,
                "Light spilling out of the bright parts of this canvas. To "
                "have only some layers glow, put them on a canvas of their "
                "own.")
      .property("intensity", &PhGlowLayerComponent::intensity,
                &PhGlowLayerComponent::setIntensity)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 2)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description, "How much light is added; 0 is none.")
      .property("threshold", &PhGlowLayerComponent::threshold,
                &PhGlowLayerComponent::setThreshold)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 4)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "The brightness it starts at, in linear light: 1 is white, and "
            "only an HDR scene has anything above it.")
      .property("softKnee", &PhGlowLayerComponent::softKnee,
                &PhGlowLayerComponent::setSoftKnee)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "How gradually it starts around the threshold.")
      .property("radius", &PhGlowLayerComponent::radius,
                &PhGlowLayerComponent::setRadius)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "How far it reaches, as a share of the canvas.")
      .property("tint", &PhGlowLayerComponent::tint,
                &PhGlowLayerComponent::setTint)
      .meta(PhMeta::Description, "The colour of the light added.");
}
