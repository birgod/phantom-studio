#include "PhUrdfImportCommand.hpp"
#include "PhUrdfImporter.hpp"
#include <PhDropServer.hpp>
#include <PhEngine.hpp>
#include <PhLog.hpp>
#include <PhNode3d.hpp>
#include <PhReflection.hpp>

PhUrdfImportCommand::PhUrdfImportCommand(PhNode3d *parent, std::string path,
                                         bool fixedBase)
    : _parentRef(parent), _path(std::move(path)), _fixedBase(fixedBase) {}

PhUrdfImportCommand::~PhUrdfImportCommand() = default;

void PhUrdfImportCommand::execute() {
  auto *parent = _parentRef.get();
  if (!parent)
    return;
  if (!_node && !_nodeRef.get()) {
    auto *drops = PhEngine::getInstance().getSubsystem<PhDropServer>();
    if (!drops)
      return;
    PhUrdfPhysicsOptions physics;
    physics.fixedBase = _fixedBase;
    _node.reset(importUrdf(_path, *drops, physics));
    if (!_node) {
      PH_LOG_ERROR("URDF: '{}' could not be imported", _path);
      return;
    }
    _nodeRef = _node.get();
  }
  if (_node)
    parent->insertChild(_node.release(), parent->getChildCount());
}

void PhUrdfImportCommand::undo() {
  auto *node = _nodeRef.get();
  auto *parent = node ? node->getParent() : nullptr;
  if (!node || !parent)
    return;
  parent->removeChild(node);
  _node.reset(node); // the command takes the robot back
}

std::string PhUrdfImportCommand::getName() const { return "Import URDF"; }

PhNode3d *PhUrdfImportCommand::importedNode() const { return _nodeRef.get(); }

PH_REGISTRATION {
  PhType<PhUrdfImportCommand>("ImportUrdfCommand")
      .module("ROS")
      .base_class<PhCommand>()
      .constructor<PhNode3d *, std::string, bool>()
      .params({"parent", "path", "fixedBase"})
      .defaults({true});
}
