#include "resource/animation/PhTimelineResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "reflection/PhReflection.hpp"

void PhTimelineResource::setTimeline(PhTimeline timeline) {
  _timeline = std::move(timeline);
  markDirty();
  notifyPropertyChanged("timeline");
  notifyPropertyChanged("duration");
}

PH_REGISTRATION {
  PhType<PhTimelineResource>("TimelineResource")
      .module("Resource")
      .type_meta(PhMeta::Category, "Animation")
      .constructor<>()
      .base_class<PhResource>()
      .type_meta(PhMeta::Creatable)
      .type_meta(PhMeta::Extensions, "timeline")
      .property<const PhTimeline &() const>("timeline",
                                            &PhTimelineResource::timeline,
                                            &PhTimelineResource::setTimeline)
      .readonly_property("duration", &PhTimelineResource::duration);
}
