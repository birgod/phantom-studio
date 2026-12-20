#include "scene/graph/nodes/scene/PhAssetNode.hpp"

#include "core/PhObjectMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/PhResource.hpp"

struct PhAssetNode::Impl {
  // Held, not leased: naming a camera must not open it. Whoever the id is
  // written into leases it the way it does any reference.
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
  auto outs = outputs();
  if (!outs.empty())
    outs.front()->setValue(
        PhVariant(_impl->asset ? _impl->asset->id() : std::string()));
}

PH_REGISTRATION {
  PhType<PhAssetNode>("AssetNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Scene")
      .property("asset", &PhAssetNode::asset, &PhAssetNode::setAsset)
      .meta(PhMeta::NoLease);
}
