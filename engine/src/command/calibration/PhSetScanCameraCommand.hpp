#pragma once

#include "command/PhCommand.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"

#include <string>

class PhObject;

// Tells a Structured Light scan which node in the scene stands where its camera
// stood (a Camera, or a Panoramic Camera for a 360 degree one): the rays of
// Place From Scan and Bake Scan To UV start there. Made from {procedure,
// target}, the target the camera component or its node.
class PH_API PhSetScanCameraCommand : public PhCommand {
public:
  PhSetScanCameraCommand(PhObject *procedure, PhObject *target);

  void execute() override;
  void undo() override;
  std::string getName() const override { return "Set Scan Camera"; }

private:
  PhRef<PhObject> _procedure;
  PhRef<PhObject> _target;
  std::string _previous;
  std::string _previousTarget;
  bool _done = false;
};
