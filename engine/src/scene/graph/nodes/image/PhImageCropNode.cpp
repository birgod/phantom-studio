#include "scene/graph/nodes/image/PhImageCropNode.hpp"

#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

struct PhImageCropNode::Impl {
  int x = 0;
  int y = 0;
  int width = 128;
  int height = 128;
};

PhImageCropNode::PhImageCropNode() : _impl(std::make_unique<Impl>()) {
  setName("Image Crop");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("image", "image");
  addOutput("image", "image");
}

PhImageCropNode::~PhImageCropNode() = default;

int PhImageCropNode::x() const { return _impl->x; }
void PhImageCropNode::setX(int x) {
  if (_impl->x == x)
    return;
  _impl->x = x;
  notifyPropertyChanged("x");
}

int PhImageCropNode::y() const { return _impl->y; }
void PhImageCropNode::setY(int y) {
  if (_impl->y == y)
    return;
  _impl->y = y;
  notifyPropertyChanged("y");
}

int PhImageCropNode::width() const { return _impl->width; }
void PhImageCropNode::setWidth(int width) {
  if (_impl->width == width)
    return;
  _impl->width = width;
  notifyPropertyChanged("width");
}

int PhImageCropNode::height() const { return _impl->height; }
void PhImageCropNode::setHeight(int height) {
  if (_impl->height == height)
    return;
  _impl->height = height;
  notifyPropertyChanged("height");
}

void PhImageCropNode::process() {
  auto ins = getInputs();
  auto outs = getOutputs();
  std::shared_ptr<PhImage> src =
      ins.empty() ? nullptr : ins[0]->value().getAs<PhImage>();
  std::shared_ptr<PhImage> out =
      src ? PhImageOps::crop(*src, _impl->x, _impl->y, _impl->width,
                             _impl->height)
          : nullptr;
  if (!outs.empty())
    outs[0]->setValue(out ? PhVariant(out) : PhVariant());
}

PH_REGISTRATION {
  PhType<PhImageCropNode>("ImageCropNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Image")
      .property(
          "x", [](const PhImageCropNode &n) { return n.x(); },
          [](PhImageCropNode &n, int v) { n.setX(v); })
      .property(
          "y", [](const PhImageCropNode &n) { return n.y(); },
          [](PhImageCropNode &n, int v) { n.setY(v); })
      .property(
          "width", [](const PhImageCropNode &n) { return n.width(); },
          [](PhImageCropNode &n, int v) { n.setWidth(v); })
      .property(
          "height", [](const PhImageCropNode &n) { return n.height(); },
          [](PhImageCropNode &n, int v) { n.setHeight(v); });
}
