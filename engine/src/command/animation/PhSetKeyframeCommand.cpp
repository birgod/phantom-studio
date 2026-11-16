#include "command/animation/PhSetKeyframeCommand.hpp"

#include "core/PhObject.hpp"
#include "reflection/PhVariant.hpp"

PhSetKeyframeCommand::PhSetKeyframeCommand(PhObject *target, std::string name,
                                           const ClipEdit &edit,
                                           std::string clipProperty)
    : _targetRef(target), _clipProperty(std::move(clipProperty)),
      _name(std::move(name)) {
  if (!target || !edit)
    return;
  _oldClip = readClip();
  _newClip = _oldClip;
  edit(_newClip);
  _valid = true;
}

PhAnimationClip PhSetKeyframeCommand::readClip() const {
  auto *target = _targetRef.get();
  if (!target)
    return {};
  PhVariant value = target->getProperty(_clipProperty);
  if (auto clip = value.getAs<PhAnimationClip>())
    return *clip;
  return {};
}

void PhSetKeyframeCommand::writeClip(const PhAnimationClip &clip) {
  auto *target = _targetRef.get();
  if (!target)
    return;
  target->setProperty(_clipProperty,
                      PhVariant(std::make_shared<PhAnimationClip>(clip)));
}

void PhSetKeyframeCommand::execute() { writeClip(_newClip); }

void PhSetKeyframeCommand::undo() { writeClip(_oldClip); }

std::unique_ptr<PhSetKeyframeCommand>
PhSetKeyframeCommand::record(PhObject *target, const std::string &path,
                             const std::string &typeName, double time,
                             const PhVariant &value, PhKeyInterp interp,
                             std::string clipProperty) {
  return std::make_unique<PhSetKeyframeCommand>(
      target, "Record Keyframe",
      [=](PhAnimationClip &clip) {
        clip.recordValue(path, typeName, time, value, interp);
      },
      std::move(clipProperty));
}

std::unique_ptr<PhSetKeyframeCommand>
PhSetKeyframeCommand::remove(PhObject *target, const std::string &path,
                             size_t channel, double time,
                             std::string clipProperty) {
  return std::make_unique<PhSetKeyframeCommand>(
      target, "Delete Keyframe",
      [=](PhAnimationClip &clip) { clip.removeKeyframe(path, channel, time); },
      std::move(clipProperty));
}
