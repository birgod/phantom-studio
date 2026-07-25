#include "PhAnimationClipResource.hpp"
#include "PhAssetServer.hpp"
#include "PhReflection.hpp"
#include "PhTypeRegistry.hpp"

void PhAnimationClipResource::setClip(PhAnimationClip clip) {
  _clip = std::move(clip);
  markDirty();
  notifyPropertyChanged("clip");
  notifyPropertyChanged("duration");
}

bool PhAnimationClipResource::loadSource(const std::string &path) {
  // Authored clips live as reflected instance data (.res). External import
  // formats are added later.
  return PhAssetServer::loadInstanceData(
      this, PhTypeRegistry::getType<PhAnimationClipResource>(), path);
}

PH_REGISTRATION {
  PhType<PhAnimationClipResource>("PhAnimationClipResource")
      .module("Phantom.Resource")
      .type_meta(PhMeta::Category, "Animation")
      .constructor<>()
      .base_class<PhResource>()
      .type_meta(PhMeta::Creatable, true)
      .type_meta(PhMeta::Extensions, "anim")
      .property("clip", &PhAnimationClipResource::getClip,
                &PhAnimationClipResource::setClip)
      .readonly_property("duration", &PhAnimationClipResource::duration);
}
