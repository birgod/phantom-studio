#pragma once

#include "PhApi.hpp"
#include "PhCommand.hpp"
#include "PhRef.hpp"
#include <memory>
#include <string>

class PhObject;
class PhSetPropertyCommand;

// Gives a Tracked Pose or a Tracked Lens the delay its Tracking Delay Meter
// measured, as one undoable step.
class PH_API PhApplyTrackingDelayCommand : public PhCommand {
public:
  explicit PhApplyTrackingDelayCommand(PhObject *component);
  ~PhApplyTrackingDelayCommand() override;

  void execute() override;
  void undo() override;
  std::string getName() const override { return "Apply Measured Delay"; }

private:
  PhRef<PhObject> _component;
  std::unique_ptr<PhSetPropertyCommand> _set;
};
