#include "PhImageToTextureNode.hpp"
#include "PhGraphPort.hpp"
#include "PhImage.hpp"
#include "PhImageTextureResource.hpp"
#include "PhReflection.hpp"

struct PhImageToTextureNode::Impl {
  PhSharedRef<PhTextureResource> texture;
  PhImage *lastPushed = nullptr; // identity only; not dereferenced
};

PhImageToTextureNode::PhImageToTextureNode() : _impl(std::make_unique<Impl>()) {
  setName("Image To Texture");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("image", "image");
}

PhImageToTextureNode::~PhImageToTextureNode() = default;

PhSharedRef<PhTextureResource> PhImageToTextureNode::texture() const {
  return _impl->texture;
}

void PhImageToTextureNode::setTexture(PhSharedRef<PhTextureResource> texture) {
  _impl->texture = std::move(texture);
  _impl->lastPushed = nullptr;
  notifyPropertyChanged("texture");
}

void PhImageToTextureNode::process() {
  auto *target = dynamic_cast<PhImageTextureResource *>(_impl->texture.get());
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
  PhType<PhImageToTextureNode>("ImageToTextureNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Image")
      .property("texture", &PhImageToTextureNode::texture,
                &PhImageToTextureNode::setTexture)
      .meta(PhMeta::NoClaim, true);
}
