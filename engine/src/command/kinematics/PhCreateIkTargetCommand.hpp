#pragma once

#include "command/PhCommand.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhKinematicTarget3d.hpp"
#include "scene/3d/components/PhFullBodyIkComponent3d.hpp"

#include <memory>
#include <optional>
#include <vector>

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

// One effector's target of a full-body IK, on the hand, foot or head.
class PH_API PhCreateEffectorTargetCommand : public PhCreateTargetNodeCommand {
public:
  PhCreateEffectorTargetCommand(PhObject *component,
                                PhFullBodyEffector effector);
  std::string getName() const override { return "Create Effector Target"; }

protected:
  std::optional<PhKinematicTargetPlacement> placement() const override;
  PhRef<PhNode3d> current() const override;
  void assign(PhRef<PhNode3d> node) const override;

private:
  PhFullBodyEffector _effector;
};

// A target on each hand, foot and the head of a full-body IK that has none
// there, as one undoable step: drag them and the body follows. The hips are
// left to help.
class PH_API PhCreateFullBodyTargetsCommand : public PhCommand {
public:
  explicit PhCreateFullBodyTargetsCommand(PhObject *component);
  ~PhCreateFullBodyTargetsCommand() override;
  // PH_API exports every special member; the vector of unique_ptr can't copy.
  PhCreateFullBodyTargetsCommand(const PhCreateFullBodyTargetsCommand &) =
      delete;
  PhCreateFullBodyTargetsCommand &
  operator=(const PhCreateFullBodyTargetsCommand &) = delete;
  std::string getName() const override { return "Create Targets"; }

  void execute() override;
  void undo() override;

private:
  PhObject *_component;
  bool _made = false;
  std::vector<std::unique_ptr<PhCreateEffectorTargetCommand>> _steps;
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
