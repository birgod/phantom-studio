#include "PhCreateIkTargetCommand.hpp"
#include "PhComponent3d.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"
#include "PhSceneEdits.hpp"
#include "PhTwoBoneIkComponent3d.hpp"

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
  parent->addChild(_node.release());
  _previous = current();
  assign(_nodeRef);
}

void PhCreateTargetNodeCommand::undo() {
  PhNode3d *node = _nodeRef.get();
  assign(_previous);
  if (!node || !node->getParent())
    return;
  node->getParent()->removeChild(node);
  _node.reset(node);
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

PH_REGISTRATION {
  PhType<PhCreateIkTargetCommand>("CreateIkTargetCommand")
      .module("Operation")
      .base_class<PhCommand>()
      .type_meta("label", std::string("Create IK Target"))
      .constructor<PhObject *>()
      .params({"component"});

  PhType<PhCreatePoleTargetCommand>("CreatePoleTargetCommand")
      .module("Operation")
      .base_class<PhCommand>()
      .type_meta("label", std::string("Create Pole Target"))
      .constructor<PhObject *>()
      .params({"component"});
}
