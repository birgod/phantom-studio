#include "scene/composite/components/PhGroupLayerComponent.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/components/PhCanvasLayerComponent.hpp"

struct PhGroupLayerComponent::Impl {
  BlendMode blendMode = BlendMode::Normal;
  PhRef<PhLayer> matte;
  MatteMode matteMode = MatteMode::Alpha;
};

PhGroupLayerComponent::PhGroupLayerComponent()
    : _impl(std::make_unique<Impl>()) {}
PhGroupLayerComponent::~PhGroupLayerComponent() = default;

void PhGroupLayerComponent::setBlendMode(BlendMode mode) {
  if (_impl->blendMode == mode)
    return;
  _impl->blendMode = mode;
  notifyPropertyChanged("blendMode");
}
PhGroupLayerComponent::BlendMode PhGroupLayerComponent::blendMode() const {
  return _impl->blendMode;
}

void PhGroupLayerComponent::setMatte(PhRef<PhLayer> layer) {
  if (_impl->matte.get() == layer.get())
    return;
  _impl->matte = std::move(layer);
  notifyPropertyChanged("matte");
}
PhRef<PhLayer> PhGroupLayerComponent::matte() const { return _impl->matte; }

void PhGroupLayerComponent::setMatteMode(MatteMode mode) {
  if (_impl->matteMode == mode)
    return;
  _impl->matteMode = mode;
  notifyPropertyChanged("matteMode");
}
PhGroupLayerComponent::MatteMode PhGroupLayerComponent::matteMode() const {
  return _impl->matteMode;
}

PhLayer *PhGroupLayerComponent::matteLayer() const {
  PhLayer *layer = _impl->matte.get();
  return layer && layer != this->layer() &&
                 _impl->matteMode != MatteMode::None &&
                 !layer->getComponent<PhCanvasLayerComponent>()
             ? layer
             : nullptr;
}

PH_REGISTRATION {
  using Group = PhGroupLayerComponent;
  using Blend = Group::BlendMode;
  using Matte = Group::MatteMode;
  PhType<Group>("GroupLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Group")
      .typeMeta(PhMeta::PresetCategory, "Composite")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Description,
                "Draws this layer and all the layers in it as one picture: "
                "faded by the layer's opacity as a whole, blended with what is "
                "under it, cut out by another layer.")
      .beginEnum<Blend>("LayerBlendMode")
      .value("Normal", Blend::Normal)
      .value("Multiply", Blend::Multiply)
      .value("Screen", Blend::Screen)
      .value("Overlay", Blend::Overlay)
      .value("Darken", Blend::Darken)
      .value("Lighten", Blend::Lighten)
      .value("ColorDodge", Blend::ColorDodge)
      .value("ColorBurn", Blend::ColorBurn)
      .value("HardLight", Blend::HardLight)
      .value("SoftLight", Blend::SoftLight)
      .value("Difference", Blend::Difference)
      .value("Exclusion", Blend::Exclusion)
      .value("Hue", Blend::Hue)
      .value("Saturation", Blend::Saturation)
      .value("Color", Blend::Color)
      .value("Luminosity", Blend::Luminosity)
      .value("Add", Blend::Add)
      .value("HardMix", Blend::HardMix)
      .endEnum()
      .property("blendMode", &Group::blendMode, &Group::setBlendMode)
      .meta(PhMeta::Description,
            "How its colours go together with those under it.")
      .property("matte", &Group::matte, &Group::setMatte)
      .meta(PhMeta::Description,
            "A layer that cuts this one out: only what lies under it is left. "
            "One in this group is not seen otherwise.")
      .beginEnum<Matte>("LayerMatteMode")
      .value("None", Matte::None)
      .value("Alpha", Matte::Alpha)
      .value("InvertedAlpha", Matte::InvertedAlpha)
      .value("Luma", Matte::Luma)
      .value("InvertedLuma", Matte::InvertedLuma)
      .endEnum()
      .property("matteMode", &Group::matteMode, &Group::setMatteMode)
      .meta(PhMeta::EditorVisibleWhen, "matte")
      .meta(PhMeta::Description,
            "What of the matte is left: what it covers (Alpha), or more the "
            "lighter it is (Luma). Inverted, it is what is taken away.");
}
