#include "PhTextureSourceNode.hpp"
#include "PhGraphPort.hpp"
#include "PhImage.hpp"
#include "PhReflection.hpp"
#include "PhResourceClaim.hpp"
#include "PhTextureResource.hpp"

struct PhTextureSourceNode::Impl {
  PhResourceClaim<PhTextureResource> texture;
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
  std::shared_ptr<const PhImage> image = tex ? tex->acquireImage() : nullptr;

  auto outs = getOutputs();
  if (!outs.empty())
    // A texture lends its pixels const; PhVariant cannot hold a const
    // shared_ptr (it casts to void to erase the type), so the const stops
    // here. Downstream image nodes treat what they read as immutable by
    // convention -- this is the one place that is not enforced.
    outs[0]->setValue(image ? PhVariant(std::const_pointer_cast<PhImage>(image))
                            : PhVariant());
}

PH_REGISTRATION {
  PhType<PhTextureSourceNode>("TextureSourceNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Image")
      .property("texture", &PhTextureSourceNode::texture,
                &PhTextureSourceNode::setTexture);
}
