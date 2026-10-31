#include "PhCreateIkTargetCommand.hpp"
#include "PhInverseKinematicsComponent3d.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"
#include "PhSceneEdits.hpp"

PhCreateIkTargetCommand::PhCreateIkTargetCommand(PhObject *component)
    : _component(dynamic_cast<PhInverseKinematicsComponent3d *>(component)) {}

PhCreateIkTargetCommand::~PhCreateIkTargetCommand() = default;

void PhCreateIkTargetCommand::execute() {
  auto *component = _component.get();
  PhNode3d *robot = component ? component->getNode() : nullptr;
  if (!robot)
    return;
  if (!_node && !_nodeRef.get()) {
    PhNode3d *tip = component->getTip().get();
    _parent = robot->getParent() ? robot->getParent() : robot;
    _node = std::make_unique<PhNode3d>(phUniqueChildName(
        _parent.get(), (tip ? tip->getName() : robot->getName()) + " Target"));
    _nodeRef = _node.get();
    // Where the tip is, in the parent's space.
    const PhNode3d &at = tip ? *tip : *robot;
    const PhMatrix4f local =
        _parent.get()->getWorldMatrix().inverse() * at.getWorldMatrix();
    const PhTransformf pose(local);
    _node->transform().setPosition(pose.position());
    _node->transform().setRotation(pose.rotation());
  }
  PhNode3d *parent = _parent.get();
  if (!parent || !_node)
    return;
  parent->addChild(_node.release());
  _previous = component->getTarget();
  component->setTarget(_nodeRef);
}

void PhCreateIkTargetCommand::undo() {
  PhNode3d *node = _nodeRef.get();
  if (auto *component = _component.get())
    component->setTarget(_previous);
  if (!node || !node->getParent())
    return;
  node->getParent()->removeChild(node);
  _node.reset(node);
}

PH_REGISTRATION {
  PhType<PhCreateIkTargetCommand>("CreateIkTargetCommand")
      .module("Operation")
      .base_class<PhCommand>()
      .type_meta("label", std::string("Create IK Target"))
      .constructor<PhObject *>()
      .params({"component"});
}
