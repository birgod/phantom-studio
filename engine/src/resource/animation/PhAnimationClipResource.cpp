#include "resource/animation/PhAnimationClipResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "reflection/PhReflection.hpp"

void PhAnimationClipResource::setClip(PhAnimationClip clip) {
  _clip = std::move(clip);
  markDirty();
  notifyPropertyChanged("clip");
  notifyPropertyChanged("duration");
}

PH_REGISTRATION {
  PhType<PhAnimationClipResource>("AnimationClipResource")
      .module("Resource")
      .type_meta(PhMeta::Category, "Animation")
      .constructor<>()
      .base_class<PhResource>()
      .type_meta(PhMeta::Creatable)
      .type_meta(PhMeta::Extensions, "anim")
      .type_meta(PhMeta::AssetIcon, "keyframes")
      .type_meta(PhMeta::AssetColor, "#c586c0")
      .property<const PhAnimationClip &() const>(
          "clip", &PhAnimationClipResource::clip,
          &PhAnimationClipResource::setClip)
      .readonly_property("duration", &PhAnimationClipResource::duration);
}
