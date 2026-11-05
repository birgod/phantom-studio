#pragma once

#include "PhApi.hpp"
#include "PhCommand.hpp"
#include "PhRef.hpp"
#include <memory>
#include <string>

class PhObject;
class PhSetPropertyCommand;

// Fits a warp to what a Structured Light scan found, as one undoable step: seen
// from where the camera was, the layer then looks flat and square whatever the
// projector's light falls on. Assumes the layer fills a canvas of the size of
// the picture scanned.
class PH_API PhFitWarpToScanCommand : public PhCommand {
public:
  explicit PhFitWarpToScanCommand(PhObject *component);
  ~PhFitWarpToScanCommand() override;

  void execute() override;
  void undo() override;
  std::string getName() const override { return "Fit Warp To Scan"; }

private:
  PhRef<PhObject> _component;
  std::unique_ptr<PhSetPropertyCommand> _set;
};
