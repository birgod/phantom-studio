#pragma once

#include "animation/PhAnimationClip.hpp"
#include "animation/PhKeyframe.hpp"
#include "command/PhCommand.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <string>

class PhObject;

// Undoable edit of an animation clip owned by a reflected object (an animation
// component or a clip resource, both exposing a "clip" PhAnimationClip
// property). Snapshots the whole clip before/after the edit; execute/undo swap
// the two via reflection. Keeps authoring on the command stack so timeline
// edits (record / delete keys) are undoable and audited like any other edit.
class PH_API PhSetKeyframeCommand : public PhCommand {
public:
  using ClipEdit = std::function<void(PhAnimationClip &)>;

  PhSetKeyframeCommand(PhObject *target, std::string name, const ClipEdit &edit,
                       std::string clipProperty = "clip");

  void execute() override;
  void undo() override;
  std::string name() const override { return _name; }
  bool valid() const { return _valid; }

  // Auto-key: record a property's current value as a keyframe at `time`.
  static std::unique_ptr<PhSetKeyframeCommand>
  record(PhObject *target, const std::string &path, const std::string &typeName,
         double time, const PhVariant &value,
         std::optional<PhKeyInterp> interp = {},
         std::string clipProperty = "clip");

  // Delete the key at `time` on one channel of a track.
  static std::unique_ptr<PhSetKeyframeCommand>
  remove(PhObject *target, const std::string &path, size_t channel, double time,
         std::string clipProperty = "clip");

private:
  PhAnimationClip readClip() const;
  void writeClip(const PhAnimationClip &clip);

  PhRef<PhObject> _targetRef;
  std::string _clipProperty;
  std::string _name;
  PhAnimationClip _oldClip;
  PhAnimationClip _newClip;
  bool _valid = false;
};
