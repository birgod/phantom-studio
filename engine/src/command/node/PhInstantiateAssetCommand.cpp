#include "command/node/PhInstantiateAssetCommand.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "core/PhLog.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/PhDropServer.hpp"

PhInstantiateAsset3dCommand::PhInstantiateAsset3dCommand(PhNode3d *parent,
                                                         std::string asset)
    : _parent(parent), _asset(std::move(asset)) {}

PhInstantiateAsset3dCommand::~PhInstantiateAsset3dCommand() = default;

void PhInstantiateAsset3dCommand::execute() {
  if (_insert) {
    _insert->execute();
    return;
  }
  PhNode3d *parent = _parent.get();
  auto *drops = PhEngine::getInstance().findSubsystem<PhDropServer>();
  PhAssetServer *assets = drops ? drops->assetServer() : nullptr;
  if (!parent || !drops || !assets)
    return;
  // By path (the .asset or its file), or by id.
  std::string path = _asset;
  const PhAsset *asset = assets->getByPath(path);
  if (!asset)
    if ((asset = assets->getById(_asset)))
      for (const auto &candidate : assets->assetPaths())
        if (const PhAsset *a = assets->getByPath(candidate); a == asset) {
          path = candidate;
          break;
        }
  PhDropPayload payload;
  payload.kind = PhDropPayload::Kind::Asset;
  payload.path = path;
  payload.typeName = asset ? asset->typeName : std::string();
  PhDropOutcome outcome = drops->resolve(PhDropTarget::Scene3d, payload);
  if (!outcome.node3d) {
    PH_LOG_WARN("InstantiateAsset3d: '{}' makes nothing in a 3D scene", _asset);
    return;
  }
  _label = "Add " + outcome.node3d->getName();
  _insert = std::make_unique<PhInsertNodeCommand>(
      parent, std::move(outcome.node3d), _label);
  _insert->execute();
}

void PhInstantiateAsset3dCommand::undo() {
  if (_insert)
    _insert->undo();
}

std::string PhInstantiateAsset3dCommand::getName() const {
  return _label.empty() ? "Add Asset" : _label;
}

PhNode3d *PhInstantiateAsset3dCommand::instantiatedNode() const {
  return _insert ? static_cast<PhNode3d *>(_insert->insertedNode()) : nullptr;
}

PH_REGISTRATION {
  PhType<PhInstantiateAsset3dCommand>("InstantiateAsset3dCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Node")
      .base_class<PhCommand>()
      .constructor<PhNode3d *, std::string>()
      .params({"parent", "asset"})
      .type_meta(PhMeta::Description,
                 "Puts an asset in a 3D scene under `parent`, as dropping it "
                 "there does: a model becomes its node tree, a prefab its "
                 "nodes. The asset by its path (.asset or its file) or id.");
}
