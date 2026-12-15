#include "command/calibration/PhApplyTrackingDelayCommand.hpp"

#include "command/property/PhSetPropertyCommand.hpp"
#include "core/PhLog.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/calibration/PhTrackingDelayResource.hpp"
#include "scene/3d/components/PhTrackedLensComponent3d.hpp"
#include "scene/3d/components/PhTrackedPoseComponent3d.hpp"

#include <algorithm>

PhApplyTrackingDelayCommand::PhApplyTrackingDelayCommand(PhObject *procedure,
                                                         PhObject *target)
    : _procedure(procedure), _component(target) {}

PhApplyTrackingDelayCommand::~PhApplyTrackingDelayCommand() = default;

void PhApplyTrackingDelayCommand::execute() {
  PhObject *component = _component.get();
  auto *meter = dynamic_cast<PhTrackingDelayResource *>(_procedure.get());
  if (!component || !meter)
    return;
  if (!_set) {
    bool has = false;
    double seconds = 0.0;
    if (dynamic_cast<PhTrackedPoseComponent3d *>(component)) {
      has = meter->hasPoseDelay();
      seconds = meter->getPoseDelay();
    } else if (dynamic_cast<PhTrackedLensComponent3d *>(component)) {
      has = meter->hasLensDelay();
      seconds = meter->getLensDelay();
    }
    if (!has) {
      PH_LOG_WARN(
          "Apply Measured Delay: the delay meter has no answer for this.");
      return;
    }
    if (seconds < 0.0)
      PH_LOG_WARN(
          "Apply Measured Delay: the picture comes {:.1f} ms ahead of the "
          "tracker, which no delay makes up for: setting none.",
          -seconds * 1e3);
    _set = std::make_unique<PhSetPropertyCommand>(
        component, "delay", PhVariant(std::max(seconds, 0.0)));
  }
  _set->execute();
  _previousTarget = meter->getAppliedTo();
  meter->setAppliedTo(component->getId());
}

void PhApplyTrackingDelayCommand::undo() {
  if (!_set || !_component.get())
    return;
  _set->undo();
  if (auto *meter = dynamic_cast<PhTrackingDelayResource *>(_procedure.get()))
    meter->setAppliedTo(_previousTarget);
}

PH_REGISTRATION {
  PhType<PhApplyTrackingDelayCommand>("ApplyTrackingDelayCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Calibration")
      .base_class<PhCommand>()
      .type_meta("label", std::string("Apply Measured Delay"))
      .constructor<PhObject *, PhObject *>()
      .params({"procedure", "target"});
}
