#include "PhUrdfImportCommand.hpp"

#include <PhEngine.hpp>
#include <core/PhLog.hpp>
#include <reflection/PhReflection.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/physics/PhPhysicsWorldComponent3d.hpp>
#include <scene/PhDropServer.hpp>
#include "PhUrdfImporter.hpp"

PhUrdfImportCommand::PhUrdfImportCommand(PhNode3d *parent, std::string path,
                                         bool fixedBase)
    : _parentRef(parent), _path(std::move(path)), _fixedBase(fixedBase) {}

PhUrdfImportCommand::~PhUrdfImportCommand() = default;

void PhUrdfImportCommand::execute() {
  auto *parent = _parentRef.get();
  if (!parent)
    return;
  if (!_node && !_nodeRef.get()) {
    PhUrdfPhysicsOptions physics;
    physics.fixedBase = _fixedBase;
    // Without the drop server (no engine running) there are no assets to
    // resolve either: the path is a file.
    auto *drops = PhEngine::getInstance().findSubsystem<PhDropServer>();
    _node = drops ? importUrdf(_path, *drops, physics)
                  : importUrdfScene(_path, nullptr, physics);
    if (!_node) {
      PH_LOG_ERROR("URDF: '{}' could not be imported", _path);
      return;
    }
    _nodeRef = _node.get();
  }
  if (!_node)
    return;
  parent->addChild(std::move(_node));

  auto *scene = dynamic_cast<PhScene3d *>(parent->getScene());
  PhNode3d *root = scene ? scene->getRootNode() : nullptr;
  if (!root)
    return;
  if (!_world && !_worldRef.get() && scene->getPhysicsWorlds().empty()) {
    _world = std::make_unique<PhNode3d>("Physics World");
    _world->addComponent(std::make_shared<PhPhysicsWorldComponent3d>());
    _worldRef = _world.get();
    PH_LOG_WARN("URDF: the scene had no physics world, so 'Physics World' was "
                "added for '{}' to simulate in",
                _nodeRef->getName());
  }
  if (_world)
    root->addChild(std::move(_world));
}

void PhUrdfImportCommand::undo() {
  if (auto *world = _worldRef.get())
    if (auto *root = world->getParent()) {
      _world = root->takeChild(world);
    }
  auto *node = _nodeRef.get();
  auto *parent = node ? node->getParent() : nullptr;
  if (!node || !parent)
    return;
  _node = parent->takeChild(node); // the command takes the robot back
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
