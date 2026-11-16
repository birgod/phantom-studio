#include "scene/graph/nodes/image/PhTextureSourceNode.hpp"

#include "core/PhImage.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/graph/PhGraphPort.hpp"

struct PhTextureSourceNode::Impl {
  PhRef<PhTextureResource> texture;
};

PhTextureSourceNode::PhTextureSourceNode() : _impl(std::make_unique<Impl>()) {
  setName("Texture Source");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("image", "image");
}

PhTextureSourceNode::~PhTextureSourceNode() = default;

PhRef<PhTextureResource> PhTextureSourceNode::texture() const {
  return _impl->texture.shared();
}

void PhTextureSourceNode::setTexture(PhRef<PhTextureResource> texture) {
  if (_impl->texture.shared() == texture.shared())
    return;
  _impl->texture = texture.shared();
  notifyPropertyChanged("texture");
}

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
