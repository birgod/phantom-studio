#pragma once

#include "command/PhCommand.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

class PhObject;
class PhSetPropertyCommand;

// Gives a Tracked Pose or a Tracked Lens the delay a Tracking Delay Meter
// measured, as one undoable step. Made from {procedure, target}.
class PH_API PhApplyTrackingDelayCommand : public PhCommand {
public:
  PhApplyTrackingDelayCommand(PhObject *procedure, PhObject *target);
  ~PhApplyTrackingDelayCommand() override;

  void execute() override;
  void undo() override;
  std::string getName() const override { return "Apply Measured Delay"; }

private:
  PhRef<PhObject> _procedure;
  PhRef<PhObject> _component;
  std::string _previousTarget;
  std::unique_ptr<PhSetPropertyCommand> _set;
};
