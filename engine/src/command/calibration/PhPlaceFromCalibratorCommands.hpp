#pragma once

#include "command/PhCommand.hpp"
#include "core/PhRef.hpp"
#include "math/PhCameraIntrinsics.hpp"
#include "math/PhMatrix.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <optional>
#include <string>
#include <vector>

class PhNode3d;
class PhObject;
class PhSetPropertyCommand;

// What a tool's step does with what it solved: moves the target's node there,
// as one undoable step, and the tool remembers the target (appliedTo). Made
// from {procedure, target}. It works the place out on the first execute, so a
// redo puts it where it was put, whatever has moved since.
class PH_API PhPlaceFromCalibratorCommand : public PhCommand {
public:
  PhPlaceFromCalibratorCommand(PhObject *procedure, PhObject *target);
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

  // The tool, as its type; null when it is another.
  template <typename T> T *procedure() const {
    return dynamic_cast<T *>(_procedure.get());
  }

  PhRef<PhObject> _procedure;
  PhRef<PhObject> _component;

private:
  std::unique_ptr<PhSetPropertyCommand> _position;
  std::unique_ptr<PhSetPropertyCommand> _rotation;
  std::string _previousTarget;
};

// Puts a projector where the room's model and a Structured Light scan agree it
// is: each place the camera saw its pixels land, by the camera's place in the
// scene (the scan's scanCamera) and what the rays from it hit. Takes the lens
// from the projector, or works it out too (the scan's scanSolvesLens).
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
  PhBakeScanToUvCommand(PhObject *procedure, PhObject *target);

  void execute() override;
  void undo() override;
  std::string getName() const override { return "Bake Scan To UV"; }

private:
  PhRef<PhObject> _procedure;
  PhRef<PhObject> _component;
  bool _worked = false;
  std::vector<float> _points;
  std::vector<float> _previous;
};

// Gives a projector the lens a Projector Calibrator solved, and puts it where
// it is relative to the scene's camera.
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

// Puts a camera's node under the node that follows its carrier, where a
// Hand-Eye Calibrator says it is on it.
class PH_API PhPlaceCameraOnCarrierCommand
    : public PhPlaceFromCalibratorCommand {
public:
  using PhPlaceFromCalibratorCommand::PhPlaceFromCalibratorCommand;
  std::string getName() const override { return "Place On Carrier"; }

protected:
  bool work(PhObject &component, PhMatrix4f &world) override;
  PhNode3d *nodeOf(PhObject &component) const override;
};

// Puts a camera where a Camera Pair Calibrator says it is from the first camera
// of the pair: the scene's camera the first's Lens Calibrator was applied to.
class PH_API PhPlaceCameraFromPairCommand
    : public PhPlaceFromCalibratorCommand {
public:
  using PhPlaceFromCalibratorCommand::PhPlaceFromCalibratorCommand;
  std::string getName() const override { return "Place From Pair"; }

protected:
  bool work(PhObject &component, PhMatrix4f &world) override;
  PhNode3d *nodeOf(PhObject &component) const override;
};

// Puts a camera where a Multi-Camera Calibrator says it is from the first
// camera: its place among the calibrator's lenses is that of the lens applied
// to it, and the first is the scene's camera the first lens was applied to.
class PH_API PhPlaceCameraFromGroupCommand
    : public PhPlaceFromCalibratorCommand {
public:
  using PhPlaceFromCalibratorCommand::PhPlaceFromCalibratorCommand;
  std::string getName() const override { return "Place From Multi-Camera"; }

protected:
  bool work(PhObject &component, PhMatrix4f &world) override;
  PhNode3d *nodeOf(PhObject &component) const override;
};

// Puts a scanner's node where a LiDAR Camera Calibrator says it is relative to
// the scene's camera.
class PH_API PhPlaceScannerFromCalibratorCommand
    : public PhPlaceFromCalibratorCommand {
public:
  using PhPlaceFromCalibratorCommand::PhPlaceFromCalibratorCommand;
  std::string getName() const override { return "Place From Camera"; }

protected:
  bool work(PhObject &component, PhMatrix4f &world) override;
  PhNode3d *nodeOf(PhObject &component) const override;
};
