#pragma once

#include "common/PhEditorApi.hpp"
#include "timeline/PhMotionSteps.hpp"
#include <math/PhTween.hpp>
#include <scene/composite/components/PhTextOutlineLayerComponent.hpp>

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

class PhObject;
class PhScene;
class PhTextLayerComponent;
class PhTimeline;

// Motions of the shadows and extrusions of texts: ordinary keys of how far
// their Text Outlines are moved. A text that has none gets one.
namespace PhShadowMotions {

using PhMotionSteps::Placed;
using Outline = PhTextOutlineLayerComponent;

struct Motion {
  const char *id;
  const char *name;
  PhMotionPresets::Kind kind;
  // What it is for, and what a text gets that has none. An Emphasis is for
  // whatever is moved aside.
  Outline::Style style;
  double seconds;
  PhTweenEasing easing;
};
PH_EDITOR_API std::span<const Motion> all();
PH_EDITOR_API const Motion *find(std::string_view id);

// One that suits the text: of a colour that can be told from the letters and
// from what is around them, down and to the right.
PH_EDITOR_API std::shared_ptr<Outline>
outlineFor(const PhTextLayerComponent &text, Outline::Style style);
// How far one is aside without any motion of what `owner` plays, which may have
// it nowhere at the moment.
PhVector2f restOf(const PhTimeline &timeline, PhObject *owner,
                  const PhTextLayerComponent &text, Outline &outline);

// The motion for the text of each of the objects (PhTextMotions::textOf), keyed
// at `time` of what `owner` plays. All of a sort that a text has go together.
PH_EDITOR_API Placed placed(PhScene &scene, PhObject *owner,
                            const std::vector<std::string> &objectIds,
                            const Motion &motion, double time,
                            const std::string &name);

} // namespace PhShadowMotions
