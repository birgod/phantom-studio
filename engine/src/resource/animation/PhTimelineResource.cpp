#include "PhTimelineResource.hpp"
#include "PhAssetServer.hpp"
#include "PhReflection.hpp"
#include "PhTypeRegistry.hpp"

void PhTimelineResource::setTimeline(PhTimeline timeline) {
  _timeline = std::move(timeline);
  markDirty();
  notifyPropertyChanged("timeline");
  notifyPropertyChanged("duration");
}

bool PhTimelineResource::loadSource(const std::string &path) {
  // Authored timelines live as reflected instance data (.res).
  return PhAssetServer::loadInstanceData(
      this, PhTypeRegistry::getType<PhTimelineResource>(), path);
}

PH_REGISTRATION {
  PhType<PhTimelineResource>("PhTimelineResource")
      .module("Phantom.Resource")
      .type_meta(PhMeta::Category, "Animation")
      .constructor<>()
      .base_class<PhResource>()
      .type_meta(PhMeta::Creatable, true)
      .type_meta(PhMeta::Extensions, "timeline")
      .property("timeline", &PhTimelineResource::getTimeline,
                &PhTimelineResource::setTimeline)
      .readonly_property("duration", &PhTimelineResource::duration);
}
