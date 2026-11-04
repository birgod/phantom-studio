#pragma once

#include "PhApi.hpp"
#include "PhCameraIntrinsics.hpp"
#include "PhCommand.hpp"
#include "PhMatrix.hpp"
#include "PhRef.hpp"
#include <memory>
#include <optional>
#include <string>

class PhNode3d;
class PhObject;
class PhSetPropertyCommand;

// What a card's command does with what a calibrator solved: moves a node there,
// as one undoable step. It works the place out on the first execute, so a redo
// puts it where it was put, whatever has moved since.
class PH_API PhPlaceFromCalibratorCommand : public PhCommand {
public:
  explicit PhPlaceFromCalibratorCommand(PhObject *component);
  ~PhPlaceFromCalibratorCommand() override;

  void execute() override;
  void undo() override;

protected:
  // Where the node goes in the world, and what else it takes. False, after
  // logging why, when there is no answer to take.
  virtual bool work(PhObject &component, PhMatrix4f &world) = 0;
  // What else goes with it. Called on every execute and undo.
  virtual void apply(PhObject &component, bool done) {
    (void)component;
    (void)done;
  }
  virtual PhNode3d *nodeOf(PhObject &component) const = 0;

  PhRef<PhObject> _component;

private:
  std::unique_ptr<PhSetPropertyCommand> _position;
  std::unique_ptr<PhSetPropertyCommand> _rotation;
};

// Gives a projector the lens its calibrator solved, and puts it where it is
// relative to the scene's camera.
class PH_API PhApplyProjectorCalibrationCommand
    : public PhPlaceFromCalibratorCommand {
public:
  using PhPlaceFromCalibratorCommand::PhPlaceFromCalibratorCommand;
  std::string getName() const override { return "Apply Calibration"; }

protected:
  bool work(PhObject &component, PhMatrix4f &world) override;
  void apply(PhObject &component, bool done) override;
  PhNode3d *nodeOf(PhObject &component) const override;

private:
  std::optional<PhCameraIntrinsics> _lens;
  std::optional<PhCameraIntrinsics> _previous;
};

// Puts a camera's node under the node that follows its carrier, where its Hand-
// Eye Calibrator says it is on it.
class PH_API PhPlaceCameraOnCarrierCommand
    : public PhPlaceFromCalibratorCommand {
public:
  using PhPlaceFromCalibratorCommand::PhPlaceFromCalibratorCommand;
  std::string getName() const override { return "Place On Carrier"; }

protected:
  bool work(PhObject &component, PhMatrix4f &world) override;
  PhNode3d *nodeOf(PhObject &component) const override;
};

// Puts a scanner's node where it is relative to the scene's camera.
class PH_API PhPlaceScannerFromCalibratorCommand
    : public PhPlaceFromCalibratorCommand {
public:
  using PhPlaceFromCalibratorCommand::PhPlaceFromCalibratorCommand;
  std::string getName() const override { return "Place From Camera"; }

protected:
  bool work(PhObject &component, PhMatrix4f &world) override;
  PhNode3d *nodeOf(PhObject &component) const override;
};
