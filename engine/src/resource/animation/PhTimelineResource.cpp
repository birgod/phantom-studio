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
      .typeMeta(PhMeta::Category, "Animation")
      .constructor<>()
      .base<PhResource>()
      .typeMeta(PhMeta::Creatable)
      .typeMeta(PhMeta::Extensions, "timeline")
      .property<const PhTimeline &() const>("timeline",
                                            &PhTimelineResource::timeline,
                                            &PhTimelineResource::setTimeline)
      .readOnlyProperty("duration", &PhTimelineResource::duration);
}
