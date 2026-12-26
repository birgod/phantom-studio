#pragma once

#include "timeline/PhKeyEdits.hpp"
#include <command/PhCommand.hpp>
#include <reflection/PhVariant.hpp>
#include <scene/PhSceneRuntime.hpp>

#include <memory>
#include <optional>
#include <string>
#include <vector>

class PhTimeline;

// What putting a motion on something comes to that is more than keys: one step
// of what is added to the scene, what is set there, and the timeline.
namespace PhMotionSteps {

// The step is null when there is nothing to do, and Auto Key has nothing to add
// to it.
struct Placed {
  std::unique_ptr<PhCommand> step;
  PhKeyEdits::Keys keys;
};

// A step of what has been `added` already, which this takes back, and of
// `edits` after it, but for those of what is locked. Null without any.
std::unique_ptr<PhCommand> stepOf(const std::string &name,
                                  std::vector<std::unique_ptr<PhCommand>> added,
                                  std::vector<PhScenePropertyEdit> edits);

// What the keys of a track make of `path`, also after the last of them; nothing
// before its first clip.
std::optional<PhVariant> valueAt(const PhTimeline &timeline, int track,
                                 const std::string &path, double time);

} // namespace PhMotionSteps
