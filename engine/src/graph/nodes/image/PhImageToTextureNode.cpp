#include "graph/nodes/image/PhImageToTextureNode.hpp"

#include "core/PhImage.hpp"
#include "core/PhObjectMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/texture/PhImageTextureResource.hpp"

struct PhImageToTextureNode::Impl {
  PhRef<PhTextureResource> texture;
  PhImage *lastPushed = nullptr; // identity only; not dereferenced
};

PhImageToTextureNode::PhImageToTextureNode() : _impl(std::make_unique<Impl>()) {
  setName("Image To Texture");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("image", "image");
}

PhImageToTextureNode::~PhImageToTextureNode() = default;

PhRef<PhTextureResource> PhImageToTextureNode::texture() const {
  return _impl->texture;
}

void PhImageToTextureNode::setTexture(PhRef<PhTextureResource> texture) {
  _impl->texture = std::move(texture);
  _impl->lastPushed = nullptr;
  notifyPropertyChanged("texture");
}

void PhImageToTextureNode::process() {
  auto *target = dynamic_cast<PhImageTextureResource *>(_impl->texture.get());
  if (!target)
    return;

  auto ins = inputs();
  std::shared_ptr<PhImage> image =
      ins.empty() ? nullptr : ins[0]->value().getAs<PhImage>();
  if (!image || image.get() == _impl->lastPushed)
    return;

  _impl->lastPushed = image.get();
  target->pushImage(std::move(image));
}

PH_REGISTRATION {
  PhType<PhImageToTextureNode>("ImageToTextureNode")
      .module("Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Image")
      .property("texture", &PhImageToTextureNode::texture,
                &PhImageToTextureNode::setTexture)
      .meta(PhMeta::NoLease);
}
