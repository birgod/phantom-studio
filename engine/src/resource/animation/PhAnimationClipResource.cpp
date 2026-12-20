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
      .typeMeta(PhMeta::Category, "Animation")
      .constructor<>()
      .base<PhResource>()
      .typeMeta(PhMeta::Creatable)
      .typeMeta(PhMeta::Extensions, "anim")
      .typeMeta(PhMeta::AssetIcon, "keyframes")
      .typeMeta(PhMeta::AssetColor, "#c586c0")
      .property<const PhAnimationClip &() const>(
          "clip", &PhAnimationClipResource::clip,
          &PhAnimationClipResource::setClip)
      .readOnlyProperty("duration", &PhAnimationClipResource::duration);
}
