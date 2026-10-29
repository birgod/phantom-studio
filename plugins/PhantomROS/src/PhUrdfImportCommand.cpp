#include "PhUrdfImportCommand.hpp"
#include "PhUrdfImporter.hpp"
#include <PhDropServer.hpp>
#include <PhEngine.hpp>
#include <PhLog.hpp>
#include <PhNode3d.hpp>
#include <PhPhysicsWorldComponent3d.hpp>
#include <PhReflection.hpp>
#include <PhScene3d.hpp>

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
    auto *drops = PhEngine::getInstance().getSubsystem<PhDropServer>();
    _node.reset(drops ? importUrdf(_path, *drops, physics)
                      : importUrdfScene(_path, nullptr, physics));
    if (!_node) {
      PH_LOG_ERROR("URDF: '{}' could not be imported", _path);
      return;
    }
    _nodeRef = _node.get();
  }
  if (!_node)
    return;
  parent->insertChild(_node.release(), parent->getChildCount());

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
    root->insertChild(_world.release(), root->getChildCount());
}

void PhUrdfImportCommand::undo() {
  if (auto *world = _worldRef.get())
    if (auto *root = world->getParent()) {
      root->removeChild(world);
      _world.reset(world);
    }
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
