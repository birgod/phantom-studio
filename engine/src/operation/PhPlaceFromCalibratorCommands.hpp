#pragma once

#include "PhApi.hpp"
#include "PhCameraIntrinsics.hpp"
#include "PhCommand.hpp"
#include "PhMatrix.hpp"
#include "PhRef.hpp"
#include <memory>
#include <optional>
#include <string>
#include <vector>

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

// Puts a projector where the room's model and a scan agree it is: each place
// the camera saw its pixels land, by the camera's place in the scene and what
// the rays from it hit. Takes the lens from the projector, or works it out too.
class PH_API PhPlaceProjectorFromScanCommand
    : public PhPlaceFromCalibratorCommand {
public:
  using PhPlaceFromCalibratorCommand::PhPlaceFromCalibratorCommand;
  std::string getName() const override { return "Place From Scan"; }

protected:
  bool work(PhObject &component, PhMatrix4f &world) override;
  void apply(PhObject &component, bool done) override;
  PhNode3d *nodeOf(PhObject &component) const override;

private:
  std::optional<PhCameraIntrinsics> _lens;
  std::optional<PhCameraIntrinsics> _previous;
};

// Keeps with the scan which place on the model's texture each projector pixel
// lights, for a warp to fit itself to. One undoable step.
class PH_API PhBakeScanToUvCommand : public PhCommand {
public:
  explicit PhBakeScanToUvCommand(PhObject *component);

  void execute() override;
  void undo() override;
  std::string getName() const override { return "Bake Scan To UV"; }

private:
  PhRef<PhObject> _component;
  bool _worked = false;
  std::vector<float> _points;
  std::vector<float> _previous;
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

// Puts a camera where its Camera Pair Calibrator says it is from the first
// camera of the pair: the scene's camera that has the first's Lens Calibrator.
class PH_API PhPlaceCameraFromPairCommand
    : public PhPlaceFromCalibratorCommand {
public:
  using PhPlaceFromCalibratorCommand::PhPlaceFromCalibratorCommand;
  std::string getName() const override { return "Place From Pair"; }

protected:
  bool work(PhObject &component, PhMatrix4f &world) override;
  PhNode3d *nodeOf(PhObject &component) const override;
};

// Puts a camera where its Multi-Camera Calibrator says it is from the first
// camera: its place among the calibrator's lenses is its own Lens
// Calibrator's, and the first is the scene's camera with the first lens.
class PH_API PhPlaceCameraFromGroupCommand
    : public PhPlaceFromCalibratorCommand {
public:
  using PhPlaceFromCalibratorCommand::PhPlaceFromCalibratorCommand;
  std::string getName() const override { return "Place From Multi-Camera"; }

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
