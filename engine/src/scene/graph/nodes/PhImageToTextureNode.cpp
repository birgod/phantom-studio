#include "PhImageToTextureNode.hpp"
#include "PhGraphPort.hpp"
#include "PhImage.hpp"
#include "PhImageTexture.hpp"
#include "PhReflection.hpp"

struct PhImageToTextureNode::Impl {
  PhSharedRef<PhTexture> texture;
  PhImage *lastPushed = nullptr; // identity only; not dereferenced
};

PhImageToTextureNode::PhImageToTextureNode() : _impl(std::make_unique<Impl>()) {
  setName("Image To Texture");
  addInput("image", "image");
}

PhImageToTextureNode::~PhImageToTextureNode() = default;

PhSharedRef<PhTexture> PhImageToTextureNode::texture() const {
  return _impl->texture;
}

void PhImageToTextureNode::setTexture(PhSharedRef<PhTexture> texture) {
  _impl->texture = std::move(texture);
  _impl->lastPushed = nullptr;
  notifyPropertyChanged("texture");
}

void PhImageToTextureNode::process() {
  auto *target = dynamic_cast<PhImageTexture *>(_impl->texture.get());
  if (!target)
    return;

  auto ins = getInputs();
  std::shared_ptr<PhImage> image =
      ins.empty() ? nullptr : ins[0]->value().getAs<PhImage>();
  if (!image || image.get() == _impl->lastPushed)
    return;

  _impl->lastPushed = image.get();
  target->pushImage(std::move(image));
}

PH_REGISTRATION {
  PhType<PhImageToTextureNode>("PhImageToTextureNode")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta("category", "Image")
      .property("texture", &PhImageToTextureNode::texture,
                &PhImageToTextureNode::setTexture);
}
