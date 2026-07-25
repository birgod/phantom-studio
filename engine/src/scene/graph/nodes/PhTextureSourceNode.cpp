#include "PhTextureSourceNode.hpp"
#include "PhGraphPort.hpp"
#include "PhImage.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include "PhTextureResource.hpp"

struct PhTextureSourceNode::Impl {
  PhResourceRef<PhTextureResource> texture;
};

PhTextureSourceNode::PhTextureSourceNode() : _impl(std::make_unique<Impl>()) {
  setName("Texture Source");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("image", "image");
}

PhTextureSourceNode::~PhTextureSourceNode() = default;

PhSharedRef<PhTextureResource> PhTextureSourceNode::texture() const {
  return _impl->texture.shared();
}

void PhTextureSourceNode::setTexture(PhSharedRef<PhTextureResource> texture) {
  if (_impl->texture.shared() == texture.shared())
    return;
  _impl->texture.set(texture.shared());
  notifyPropertyChanged("texture");
}

void PhTextureSourceNode::onLoad() { _impl->texture.setActive(true); }
void PhTextureSourceNode::onUnload() { _impl->texture.setActive(false); }

void PhTextureSourceNode::process() {
  auto *tex = _impl->texture.get();
  std::shared_ptr<PhImage> image = tex ? tex->acquireImage() : nullptr;

  auto outs = getOutputs();
  if (!outs.empty())
    outs[0]->setValue(image ? PhVariant(image) : PhVariant());
}

PH_REGISTRATION {
  PhType<PhTextureSourceNode>("PhTextureSourceNode")
      .module("Phantom.Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Image")
      .property("texture", &PhTextureSourceNode::texture,
                &PhTextureSourceNode::setTexture);
}
