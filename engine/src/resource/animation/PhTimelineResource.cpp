#include "resource/animation/PhTimelineResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "reflection/PhReflection.hpp"

PhTimelineResource::PhTimelineResource()
    : _timeline(std::make_shared<const PhTimeline>()) {}

void PhTimelineResource::setTimeline(PhTimeline timeline) {
  _timeline.set(std::make_shared<const PhTimeline>(std::move(timeline)));
  markDirty();
  notifyPropertyChanged("timeline");
  notifyPropertyChanged("duration");
}

PH_REGISTRATION {
  PhType<PhTimelineResource>("TimelineResource")
      .module("Resource")
      .typeMeta(PhMeta::Category, "Animation")
      .typeMeta(PhMeta::Description,
                "A timeline Timeline components of a scene can share. Edited "
                "in the Timeline panel, on a node that plays it.")
      .constructor<>()
      .base<PhResource>()
      .typeMeta(PhMeta::Creatable)
      .typeMeta(PhMeta::Extensions, "timeline")
      .typeMeta(PhMeta::AssetEditor, "timeline")
      .property(
          "timeline",
          [](const PhTimelineResource &resource) {
            return *resource.timeline();
          },
          &PhTimelineResource::setTimeline)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description, "Its tracks, clips and keys.")
      .readOnlyProperty("duration", &PhTimelineResource::duration)
      .meta(PhMeta::Unit, "s");
}
