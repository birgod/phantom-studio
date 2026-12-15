#pragma once

#include "command/PhCommand.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

class PhObject;
class PhSetPropertyCommand;

// Fits a warp to what a Structured Light scan found, as one undoable step: seen
// from where the camera was, the layer then looks flat and square whatever the
// projector's light falls on. Assumes the layer fills a canvas of the size of
// the picture scanned. Made from {procedure, target}: how to fit (warpFit,
// warpRegion) is the scan's.
class PH_API PhFitWarpToScanCommand : public PhCommand {
public:
  PhFitWarpToScanCommand(PhObject *procedure, PhObject *target);
  ~PhFitWarpToScanCommand() override;

  void execute() override;
  void undo() override;
  std::string getName() const override { return "Fit Warp To Scan"; }

private:
  PhRef<PhObject> _procedure;
  PhRef<PhObject> _component;
  std::string _previousTarget;
  std::unique_ptr<PhSetPropertyCommand> _set;
};
