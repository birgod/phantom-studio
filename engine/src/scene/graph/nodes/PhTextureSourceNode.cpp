#include "PhTextureSourceNode.hpp"
#include "PhGraphPort.hpp"
#include "PhImage.hpp"
#include "PhImageTexture.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"

struct PhTextureSourceNode::Impl {
  PhResourceRef<PhTexture> texture;
};

PhTextureSourceNode::PhTextureSourceNode() : _impl(std::make_unique<Impl>()) {
  setName("Texture Source");
  addOutput("image", "image");
}

PhTextureSourceNode::~PhTextureSourceNode() = default;

PhSharedRef<PhTexture> PhTextureSourceNode::texture() const {
  return _impl->texture.shared();
}

void PhTextureSourceNode::setTexture(PhSharedRef<PhTexture> texture) {
  if (_impl->texture.shared() == texture.shared())
    return;
  _impl->texture.set(texture.shared());
  notifyPropertyChanged("texture");
}

void PhTextureSourceNode::onLoad() { _impl->texture.setActive(true); }
void PhTextureSourceNode::onUnload() { _impl->texture.setActive(false); }

void PhTextureSourceNode::process() {
  std::shared_ptr<PhImage> image;
  if (auto *tex = dynamic_cast<PhImageTexture *>(_impl->texture.get()))
    image = tex->getImage();

  auto outs = getOutputs();
  if (!outs.empty())
    outs[0]->setValue(image ? PhVariant(image) : PhVariant());
}

PH_REGISTRATION {
  PhType<PhTextureSourceNode>("PhTextureSourceNode")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta("category", "Image")
      .property("texture", &PhTextureSourceNode::texture,
                &PhTextureSourceNode::setTexture);
}
