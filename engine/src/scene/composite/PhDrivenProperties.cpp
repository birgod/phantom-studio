#include "scene/composite/PhDrivenProperties.hpp"

#include "animation/PhAnimationBinding.hpp"
#include "animation/PhTimeline.hpp"
#include "expression/PhObjectExpressions.hpp"
#include "scene/composite/components/PhAnimationLayerComponent.hpp"
#include "scene/composite/components/PhTimelineLayerComponent.hpp"

bool phIsDriven(const PhObject &object, std::string_view property,
                const std::vector<PhObject *> &all) {
  // "size.x" is the size.
  const auto isIt = [&](std::string_view name) {
    return name.substr(0, name.find('.')) == property;
  };
  for (const auto &[key, entry] : PhObjectExpressions::of(object))
    if (isIt(PhObjectExpressions::Target(key).property))
      return true;
  for (const PhObject *each : all) {
    if (const auto *timeline =
            dynamic_cast<const PhTimelineLayerComponent *>(each)) {
      for (const PhTimelineTrack &track :
           timeline->player().activeTimeline().tracks())
        if (track.kind == PhTimelineTrackKind::Animation &&
            track.target == object.id())
          for (const PhTimelineClip &clip : track.clips)
            for (const PhAnimationTrack &keys : clip.animation.tracks())
              if (isIt(PhAnimationBinding(keys.path(), {}).property()))
                return true;
    } else if (const auto *animation =
                   dynamic_cast<const PhAnimationLayerComponent *>(each)) {
      if (animation->animates(object, property))
        return true;
    }
  }
  return false;
}
