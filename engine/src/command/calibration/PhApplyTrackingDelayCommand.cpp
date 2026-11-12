#include "PhApplyTrackingDelayCommand.hpp"
#include "PhLog.hpp"
#include "PhReflection.hpp"
#include "PhSetPropertyCommand.hpp"
#include "PhTrackedLensComponent3d.hpp"
#include "PhTrackedPoseComponent3d.hpp"
#include "PhTrackingDelayResource.hpp"
#include <algorithm>

PhApplyTrackingDelayCommand::PhApplyTrackingDelayCommand(PhObject *component)
    : _component(component) {}

PhApplyTrackingDelayCommand::~PhApplyTrackingDelayCommand() = default;

void PhApplyTrackingDelayCommand::execute() {
  PhObject *component = _component.get();
  if (!component)
    return;
  if (!_set) {
    bool has = false;
    double seconds = 0.0;
    if (auto *pose = dynamic_cast<PhTrackedPoseComponent3d *>(component)) {
      if (auto meter = pose->getDelayMeter(); meter.get()) {
        has = meter->hasPoseDelay();
        seconds = meter->getPoseDelay();
      }
    } else if (auto *lens =
                   dynamic_cast<PhTrackedLensComponent3d *>(component)) {
      if (auto meter = lens->getDelayMeter(); meter.get()) {
        has = meter->hasLensDelay();
        seconds = meter->getLensDelay();
      }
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
}

void PhApplyTrackingDelayCommand::undo() {
  if (_set && _component.get())
    _set->undo();
}

PH_REGISTRATION {
  PhType<PhApplyTrackingDelayCommand>("ApplyTrackingDelayCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Calibration")
      .base_class<PhCommand>()
      .type_meta("label", std::string("Apply Measured Delay"))
      .constructor<PhObject *>()
      .params({"component"});
}
