#pragma once

#include "command/PhCommand.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

class PhNode3d;
class PhObject;

// Puts what a Photo Reconstruction found into a scene, under the node it is
// given: a node showing its points (a Sensor component on its "Points") and
// in it a camera for each placed photo, where the photo was taken from and
// with the lens it was taken through. Look through one and the points lie on
// what the photo shows. One undoable step; made from {procedure, target}.
class PH_API PhPlacePhotoCamerasCommand : public PhCommand {
public:
  PhPlacePhotoCamerasCommand(PhObject *procedure, PhObject *target);
  ~PhPlacePhotoCamerasCommand() override;

  void execute() override;
  void undo() override;
  std::string getName() const override { return "Place Cameras"; }

  PhNode3d *createdNode() const { return _placed.get(); }

private:
  PhRef<PhObject> _procedure;
  PhRef<PhNode3d> _parent;
  std::unique_ptr<PhNode3d> _node; // owned while not in the scene
  PhRef<PhNode3d> _placed;
};
