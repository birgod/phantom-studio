#include "scene/composite/components/PhBlurLayerComponent.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <cmath>

PhBlurLayerComponent::PhBlurLayerComponent() = default;
PhBlurLayerComponent::~PhBlurLayerComponent() = default;

void PhBlurLayerComponent::setRadius(float radius) {
  if (!std::isfinite(radius))
    return;
  radius = std::clamp(radius, 0.0f, 10000.0f);
  if (_radius == radius)
    return;
  _radius = radius;
  notifyPropertyChanged("radius");
}

PH_REGISTRATION {
  PhType<PhBlurLayerComponent>("BlurLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Label, "Blur")
      .typeMeta(PhMeta::Description,
                "Puts this layer and all the layers in it, or a whole canvas, "
                "out of focus.")
      .property("radius", &PhBlurLayerComponent::radius,
                &PhBlurLayerComponent::setRadius)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 1.0)
      .meta(PhMeta::Description, "About how far a point of it spreads.");
}
