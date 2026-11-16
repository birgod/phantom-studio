#include "command/kinematics/PhCreateIkTargetCommand.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhTwoBoneIkComponent3d.hpp"
#include "scene/PhSceneEdits.hpp"

PhCreateTargetNodeCommand::PhCreateTargetNodeCommand(PhObject *component)
    : _component(dynamic_cast<PhComponent3d *>(component)) {}

PhCreateTargetNodeCommand::~PhCreateTargetNodeCommand() = default;

void PhCreateTargetNodeCommand::execute() {
  if (!_node && !_nodeRef.get()) {
    const auto where = placement();
    if (!where || !where->parent)
      return;
    _parent = PhRef<PhNode3d>(where->parent);
    _node = std::make_unique<PhNode3d>(
        phUniqueChildName(where->parent, where->name));
    _nodeRef = PhRef<PhNode3d>(_node.get());
    // Where it was asked for, in the parent's space.
    const PhTransformf pose(where->parent->getWorldMatrix().inverse() *
                            where->world);
    _node->transform().setPosition(pose.position());
    _node->transform().setRotation(pose.rotation());
  }
  PhNode3d *parent = _parent.get();
  if (!parent || !_node)
    return;
  parent->addChild(std::move(_node));
  _previous = current();
  assign(_nodeRef);
}

void PhCreateTargetNodeCommand::undo() {
  PhNode3d *node = _nodeRef.get();
  assign(_previous);
  if (!node || !node->getParent())
    return;
  _node = node->getParent()->takeChild(node);
}

namespace {

PhKinematicTargetHolder3d *holderOf(PhComponent3d *component) {
  return dynamic_cast<PhKinematicTargetHolder3d *>(component);
}

} // namespace

std::optional<PhKinematicTargetPlacement>
PhCreateIkTargetCommand::placement() const {
  auto *holder = holderOf(component());
  return holder ? holder->targetPlacement() : std::nullopt;
}

PhRef<PhNode3d> PhCreateIkTargetCommand::current() const {
  auto *holder = holderOf(component());
  return holder ? holder->getTarget() : PhRef<PhNode3d>();
}

void PhCreateIkTargetCommand::assign(PhRef<PhNode3d> node) const {
  if (auto *holder = holderOf(component()))
    holder->setTarget(std::move(node));
}

std::optional<PhKinematicTargetPlacement>
PhCreatePoleTargetCommand::placement() const {
  auto *ik = dynamic_cast<PhTwoBoneIkComponent3d *>(component());
  return ik ? ik->polePlacement() : std::nullopt;
}

PhRef<PhNode3d> PhCreatePoleTargetCommand::current() const {
  auto *ik = dynamic_cast<PhTwoBoneIkComponent3d *>(component());
  return ik ? ik->getPole() : PhRef<PhNode3d>();
}

void PhCreatePoleTargetCommand::assign(PhRef<PhNode3d> node) const {
  if (auto *ik = dynamic_cast<PhTwoBoneIkComponent3d *>(component()))
    ik->setPole(std::move(node));
}

PhCreateEffectorTargetCommand::PhCreateEffectorTargetCommand(
    PhObject *component, PhFullBodyEffector effector)
    : PhCreateTargetNodeCommand(component), _effector(effector) {}

std::optional<PhKinematicTargetPlacement>
PhCreateEffectorTargetCommand::placement() const {
  auto *ik = dynamic_cast<PhFullBodyIkComponent3d *>(component());
  return ik ? ik->effectorPlacement(_effector) : std::nullopt;
}

PhRef<PhNode3d> PhCreateEffectorTargetCommand::current() const {
  auto *ik = dynamic_cast<PhFullBodyIkComponent3d *>(component());
  return ik ? ik->getEffectorTarget(_effector) : PhRef<PhNode3d>();
}

void PhCreateEffectorTargetCommand::assign(PhRef<PhNode3d> node) const {
  if (auto *ik = dynamic_cast<PhFullBodyIkComponent3d *>(component()))
    ik->setEffectorTarget(_effector, std::move(node));
}

PhCreateFullBodyTargetsCommand::PhCreateFullBodyTargetsCommand(
    PhObject *component)
    : _component(component) {}

PhCreateFullBodyTargetsCommand::~PhCreateFullBodyTargetsCommand() = default;

void PhCreateFullBodyTargetsCommand::execute() {
  if (!_made) {
    _made = true;
    auto *ik = dynamic_cast<PhFullBodyIkComponent3d *>(_component);
    if (!ik)
      return;
    for (PhFullBodyEffector e :
         {PhFullBodyEffector::Head, PhFullBodyEffector::LeftHand,
          PhFullBodyEffector::RightHand, PhFullBodyEffector::LeftFoot,
          PhFullBodyEffector::RightFoot})
      if (!ik->getEffectorTarget(e).get() && ik->effectorPlacement(e))
        _steps.push_back(
            std::make_unique<PhCreateEffectorTargetCommand>(_component, e));
  }
  for (auto &step : _steps)
    step->execute();
}

void PhCreateFullBodyTargetsCommand::undo() {
  for (auto it = _steps.rbegin(); it != _steps.rend(); ++it)
    (*it)->undo();
}

PH_REGISTRATION {
  PhType<PhCreateFullBodyTargetsCommand>("CreateFullBodyTargetsCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Kinematics")
      .base_class<PhCommand>()
      .type_meta("label", std::string("Create Targets"))
      .constructor<PhObject *>()
      .params({"component"});

  PhType<PhCreateIkTargetCommand>("CreateIkTargetCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Kinematics")
      .base_class<PhCommand>()
      .type_meta("label", std::string("Create IK Target"))
      .constructor<PhObject *>()
      .params({"component"});

  PhType<PhCreatePoleTargetCommand>("CreatePoleTargetCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Kinematics")
      .base_class<PhCommand>()
      .type_meta("label", std::string("Create Pole Target"))
      .constructor<PhObject *>()
      .params({"component"});
}
