#pragma once

#include "PhApi.hpp"
#include "PhCommand.hpp"
#include "PhKinematicTarget3d.hpp"
#include "PhRef.hpp"
#include <memory>
#include <optional>

class PhComponent3d;
class PhNode3d;
class PhObject;

// Puts a new node where a component wants one and hands it the node, as one
// undoable step. The two below say which component and which of its nodes.
class PH_API PhCreateTargetNodeCommand : public PhCommand {
public:
  explicit PhCreateTargetNodeCommand(PhObject *component);
  ~PhCreateTargetNodeCommand() override;

  void execute() override;
  void undo() override;

  PhNode3d *createdNode() const { return _nodeRef.get(); }

protected:
  PhComponent3d *component() const { return _component.get(); }
  virtual std::optional<PhKinematicTargetPlacement> placement() const = 0;
  virtual PhRef<PhNode3d> current() const = 0;
  virtual void assign(PhRef<PhNode3d> node) const = 0;

private:
  PhRef<PhComponent3d> _component;
  PhRef<PhNode3d> _previous;
  std::unique_ptr<PhNode3d> _node; // owned while not in the scene
  PhRef<PhNode3d> _nodeRef;
  PhRef<PhNode3d> _parent;
};

// The target of any component that keeps something on one (IK, two-bone IK,
// look at: PhKinematicTargetHolder3d), where it wants it -- on the tip, beside
// what it moves -- so the arm follows as the target is dragged.
class PH_API PhCreateIkTargetCommand : public PhCreateTargetNodeCommand {
public:
  using PhCreateTargetNodeCommand::PhCreateTargetNodeCommand;
  std::string getName() const override { return "Create IK Target"; }

protected:
  std::optional<PhKinematicTargetPlacement> placement() const override;
  PhRef<PhNode3d> current() const override;
  void assign(PhRef<PhNode3d> node) const override;
};

// A two-bone IK's pole, out in front of the elbow the way it bends now, so
// that adding it changes nothing until it is moved.
class PH_API PhCreatePoleTargetCommand : public PhCreateTargetNodeCommand {
public:
  using PhCreateTargetNodeCommand::PhCreateTargetNodeCommand;
  std::string getName() const override { return "Create Pole Target"; }

protected:
  std::optional<PhKinematicTargetPlacement> placement() const override;
  PhRef<PhNode3d> current() const override;
  void assign(PhRef<PhNode3d> node) const override;
};
