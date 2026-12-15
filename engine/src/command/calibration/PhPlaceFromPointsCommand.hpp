#pragma once

#include "command/PhCommand.hpp"
#include "core/PhRef.hpp"
#include "math/PhCameraIntrinsics.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <optional>
#include <string>

class PhObject;
class PhSetPropertyCommand;

// Puts a camera or a projector where a Point Align says it has to be for each
// of the places marked to land on its pixel, as one undoable step. With Solve
// Lens, gives it the lens as well. Made from {procedure, target}.
class PH_API PhPlaceFromPointsCommand : public PhCommand {
public:
  PhPlaceFromPointsCommand(PhObject *procedure, PhObject *target);
  ~PhPlaceFromPointsCommand() override;

  void execute() override;
  void undo() override;
  std::string getName() const override { return "Place From Points"; }

private:
  PhRef<PhObject> _procedure;
  PhRef<PhObject> _component;
  std::string _previousTarget;
  // Made on the first execute: redo puts it where it was put, wherever the
  // points have gone since.
  std::unique_ptr<PhSetPropertyCommand> _position;
  std::unique_ptr<PhSetPropertyCommand> _rotation;
  std::optional<PhCameraIntrinsics> _lens;
  std::optional<PhCameraIntrinsics> _previousLens;

  void setLens(const PhCameraIntrinsics &lens);
};
