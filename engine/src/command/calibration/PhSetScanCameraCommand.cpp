#include "command/calibration/PhSetScanCameraCommand.hpp"

#include "core/PhLog.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/calibration/PhStructuredLightResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/PhNodeComponent.hpp"

PhSetScanCameraCommand::PhSetScanCameraCommand(PhObject *procedure,
                                               PhObject *target)
    : _procedure(procedure), _target(target) {}

void PhSetScanCameraCommand::execute() {
  auto *scanner = dynamic_cast<PhStructuredLightResource *>(_procedure.get());
  PhObject *target = _target.get();
  if (!scanner || !target)
    return;
  // A component is known by the node it is on: that is what the rays leave.
  PhObject *node = target;
  if (auto *component = dynamic_cast<PhNodeComponent *>(target))
    node = component->ownerNode();
  if (!dynamic_cast<PhNode3d *>(node)) {
    PH_LOG_WARN("Set Scan Camera: that is not a camera in a 3D scene.");
    return;
  }
  _previous = scanner->getScanCamera();
  scanner->setScanCamera(node->getId());
  _previousTarget = scanner->getAppliedTo();
  scanner->setAppliedTo(target->getId());
  _done = true;
}

void PhSetScanCameraCommand::undo() {
  auto *scanner = dynamic_cast<PhStructuredLightResource *>(_procedure.get());
  if (!_done || !scanner)
    return;
  scanner->setScanCamera(_previous);
  scanner->setAppliedTo(_previousTarget);
  _done = false;
}

PH_REGISTRATION {
  PhType<PhSetScanCameraCommand>("SetScanCameraCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Calibration")
      .base_class<PhCommand>()
      .type_meta("label", std::string("Set Scan Camera"))
      .constructor<PhObject *, PhObject *>()
      .params({"procedure", "target"});
}
