#include "graph/nodes/image/PhImageCropNode.hpp"

#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

struct PhImageCropNode::Impl {
  int x = 0;
  int y = 0;
  int cropWidth = 128;
  int cropHeight = 128;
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

int PhImageCropNode::cropWidth() const { return _impl->cropWidth; }
void PhImageCropNode::setCropWidth(int cropWidth) {
  if (_impl->cropWidth == cropWidth)
    return;
  _impl->cropWidth = cropWidth;
  notifyPropertyChanged("cropWidth");
}

int PhImageCropNode::cropHeight() const { return _impl->cropHeight; }
void PhImageCropNode::setCropHeight(int cropHeight) {
  if (_impl->cropHeight == cropHeight)
    return;
  _impl->cropHeight = cropHeight;
  notifyPropertyChanged("cropHeight");
}

void PhImageCropNode::process() {
  auto ins = inputs();
  auto outs = outputs();
  std::shared_ptr<PhImage> src =
      ins.empty() ? nullptr : ins[0]->value().getAs<PhImage>();
  std::shared_ptr<PhImage> out =
      src ? PhImageOps::crop(*src, _impl->x, _impl->y, _impl->cropWidth,
                             _impl->cropHeight)
          : nullptr;
  if (!outs.empty())
    outs[0]->setValue(out ? PhVariant(out) : PhVariant());
}

PH_REGISTRATION {
  PhType<PhImageCropNode>("ImageCropNode")
      .module("Graph")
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
          "cropWidth", [](const PhImageCropNode &n) { return n.cropWidth(); },
          [](PhImageCropNode &n, int v) { n.setCropWidth(v); })
      .property(
          "cropHeight", [](const PhImageCropNode &n) { return n.cropHeight(); },
          [](PhImageCropNode &n, int v) { n.setCropHeight(v); });
}
