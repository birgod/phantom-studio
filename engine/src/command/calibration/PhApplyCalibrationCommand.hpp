#pragma once

#include "command/PhCommand.hpp"
#include "core/PhRef.hpp"
#include "math/PhCameraIntrinsics.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <optional>
#include <string>
#include <vector>

class PhCameraComponent3d;
class PhLensCalibratorResource;
class PhObject;
class PhSetPropertyCommand;

// Gives a camera the lens a Lens Calibrator solved: the resolution, the field
// of view, the lens shift, the pixel aspect and the distortion, as one undoable
// step. One of the calibrator's procedure commands: {procedure, target}.
class PH_API PhApplyLensCalibrationCommand : public PhCommand {
public:
  PhApplyLensCalibrationCommand(PhObject *procedure, PhObject *target);

  void execute() override;
  void undo() override;
  std::string getName() const override { return "Apply Calibration"; }

private:
  struct Optics {
    PhVector2i resolution;
    float fieldOfView = 0.0f;
    PhVector2f lensShift;
    float pixelAspect = 1.0f;
    PhLensDistortion distortion = PhLensDistortion::None;
    std::vector<float> coefficients;
  };

  PhRef<PhLensCalibratorResource> _calibrator;
  PhRef<PhCameraComponent3d> _camera;
  std::optional<Optics> _previous;
  std::string _previousTarget;
};

// Puts a camera's node where it must be to see the board as a Lens Calibrator
// sees it now: relative to the Calibration Board component in the scene that
// holds the same board, or with the board at the scene's origin when there is
// none. One of the calibrator's procedure commands: {procedure, target}.
class PH_API PhPlaceCameraFromBoardCommand : public PhCommand {
public:
  PhPlaceCameraFromBoardCommand(PhObject *procedure, PhObject *target);
  ~PhPlaceCameraFromBoardCommand() override;

  void execute() override;
  void undo() override;
  std::string getName() const override { return "Place From Board"; }

private:
  PhRef<PhLensCalibratorResource> _calibrator;
  PhRef<PhCameraComponent3d> _camera;
  std::string _previousTarget;
  // Made on the first execute, from what was in view then: redo puts it where
  // it was put, wherever the board has gone since.
  std::unique_ptr<PhSetPropertyCommand> _position;
  std::unique_ptr<PhSetPropertyCommand> _rotation;
};
