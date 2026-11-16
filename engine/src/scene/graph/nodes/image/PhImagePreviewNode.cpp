#include "scene/graph/nodes/image/PhImagePreviewNode.hpp"

#include "core/PhImage.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

struct PhImagePreviewNode::Impl {
  std::shared_ptr<PhImage> image;
};

PhImagePreviewNode::PhImagePreviewNode() : _impl(std::make_unique<Impl>()) {
  setName("Image Preview");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("image", "image");
  // Showing the picture is all this node is for.
  setPreviewVisible(true);
}

PhImagePreviewNode::~PhImagePreviewNode() = default;

std::shared_ptr<PhImage> PhImagePreviewNode::image() const {
  return _impl->image;
}

int PhImagePreviewNode::imageWidth() const {
  return _impl->image ? _impl->image->width() : 0;
}

int PhImagePreviewNode::imageHeight() const {
  return _impl->image ? _impl->image->height() : 0;
}

bool PhImagePreviewNode::hasImage() const { return _impl->image != nullptr; }

void PhImagePreviewNode::onStart() { _impl->image.reset(); }

void PhImagePreviewNode::onStop() { _impl->image.reset(); }

void PhImagePreviewNode::process() {
  auto ins = getInputs();
  _impl->image = ins.empty() ? nullptr : ins[0]->value().getAs<PhImage>();
}

PH_REGISTRATION {
  PhType<PhImagePreviewNode>("ImagePreviewNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Image")
      .readonly_property("imageWidth", &PhImagePreviewNode::imageWidth)
      .readonly_property("imageHeight", &PhImagePreviewNode::imageHeight)
      .readonly_property("hasImage", &PhImagePreviewNode::hasImage);
}
