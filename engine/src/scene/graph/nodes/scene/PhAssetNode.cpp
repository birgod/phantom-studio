#include "scene/graph/nodes/scene/PhAssetNode.hpp"

#include "reflection/PhReflection.hpp"
#include "resource/PhResource.hpp"
#include "scene/graph/PhGraphPort.hpp"

struct PhAssetNode::Impl {
  // Held, not claimed: naming a camera must not open it. Whoever the id is
  // written into claims it the way it claims any reference.
  PhRef<PhResource> asset;
};

PhAssetNode::PhAssetNode() : _impl(std::make_unique<Impl>()) {
  setName("Asset");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addOutput("id", "string");
}

PhAssetNode::~PhAssetNode() = default;

PhRef<PhResource> PhAssetNode::asset() const { return _impl->asset; }

void PhAssetNode::setAsset(PhRef<PhResource> asset) {
  if (_impl->asset.shared() == asset.shared())
    return;
  _impl->asset = std::move(asset);
  notifyPropertyChanged("asset");
}

void PhAssetNode::process() {
  auto outs = getOutputs();
  if (!outs.empty())
    outs.front()->setValue(
        PhVariant(_impl->asset ? _impl->asset->getId() : std::string()));
}

PH_REGISTRATION {
  PhType<PhAssetNode>("AssetNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Scene")
      .property("asset", &PhAssetNode::asset, &PhAssetNode::setAsset)
      .meta(PhMeta::NoClaim, true);
}
