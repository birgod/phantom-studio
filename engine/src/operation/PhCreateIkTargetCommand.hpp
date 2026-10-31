#pragma once

#include "PhApi.hpp"
#include "PhCommand.hpp"
#include "PhRef.hpp"
#include <memory>

class PhInverseKinematicsComponent3d;
class PhNode3d;
class PhObject;

// Puts a target node where an IK component's tip is and makes it the target,
// as one undoable step: the arm then follows it as it is dragged. The node
// goes beside the robot (under the robot node's parent), so moving the robot
// does not move it.
class PH_API PhCreateIkTargetCommand : public PhCommand {
public:
  explicit PhCreateIkTargetCommand(PhObject *component);
  ~PhCreateIkTargetCommand() override;

  void execute() override;
  void undo() override;
  std::string getName() const override { return "Create IK Target"; }

  PhNode3d *createdNode() const { return _nodeRef.get(); }

private:
  PhRef<PhInverseKinematicsComponent3d> _component;
  PhRef<PhNode3d> _previous;
  std::unique_ptr<PhNode3d> _node; // owned while not in the scene
  PhRef<PhNode3d> _nodeRef;
  PhRef<PhNode3d> _parent;
};
