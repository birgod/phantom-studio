#include "resource/animation/PhAnimationClipResource.hpp"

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
      .type_meta(PhMeta::Creatable, true)
      .type_meta(PhMeta::Extensions, "anim")
      .property("clip", &PhAnimationClipResource::getClip,
                &PhAnimationClipResource::setClip)
      .readonly_property("duration", &PhAnimationClipResource::duration);
}
