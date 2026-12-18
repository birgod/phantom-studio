#include "graph/nodes/image/PhImageResizeNode.hpp"

#include "core/PhImage.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

struct PhImageResizeNode::Impl {
  int imageWidth = 256;
  int imageHeight = 256;
  PhImageOps::ResizeFilter filter = PhImageOps::ResizeFilter::Bilinear;
};

PhImageResizeNode::PhImageResizeNode() : _impl(std::make_unique<Impl>()) {
  setName("Image Resize");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("image", "image");
  addOutput("image", "image");
}

PhImageResizeNode::~PhImageResizeNode() = default;

int PhImageResizeNode::imageWidth() const { return _impl->imageWidth; }
void PhImageResizeNode::setImageWidth(int imageWidth) {
  if (_impl->imageWidth == imageWidth)
    return;
  _impl->imageWidth = imageWidth;
  notifyPropertyChanged("imageWidth");
}

int PhImageResizeNode::imageHeight() const { return _impl->imageHeight; }
void PhImageResizeNode::setImageHeight(int imageHeight) {
  if (_impl->imageHeight == imageHeight)
    return;
  _impl->imageHeight = imageHeight;
  notifyPropertyChanged("imageHeight");
}

PhImageOps::ResizeFilter PhImageResizeNode::filter() const {
  return _impl->filter;
}
void PhImageResizeNode::setFilter(PhImageOps::ResizeFilter filter) {
  if (_impl->filter == filter)
    return;
  _impl->filter = filter;
  notifyPropertyChanged("filter");
}

void PhImageResizeNode::process() {
  auto ins = inputs();
  auto outs = outputs();
  std::shared_ptr<PhImage> src =
      ins.empty() ? nullptr : ins[0]->value().getAs<PhImage>();
  std::shared_ptr<PhImage> out =
      src ? PhImageOps::resize(*src, _impl->imageWidth, _impl->imageHeight,
                               _impl->filter)
          : nullptr;
  if (!outs.empty())
    outs[0]->setValue(out ? PhVariant(out) : PhVariant());
}

PH_REGISTRATION {
  PhType<PhImageResizeNode>("ImageResizeNode")
      .module("Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Image")
      .begin_enum<PhImageOps::ResizeFilter>("ResizeFilter")
      .value("Nearest", PhImageOps::ResizeFilter::Nearest)
      .value("Bilinear", PhImageOps::ResizeFilter::Bilinear)
      .end_enum()
      .property(
          "imageWidth",
          [](const PhImageResizeNode &n) { return n.imageWidth(); },
          [](PhImageResizeNode &n, int v) { n.setImageWidth(v); })
      .property(
          "imageHeight",
          [](const PhImageResizeNode &n) { return n.imageHeight(); },
          [](PhImageResizeNode &n, int v) { n.setImageHeight(v); })
      .property(
          "filter",
          [](const PhImageResizeNode &n) {
            return static_cast<int>(n.filter());
          },
          [](PhImageResizeNode &n, int v) {
            n.setFilter(static_cast<PhImageOps::ResizeFilter>(v));
          })
      .meta(PhMeta::Enum, "ResizeFilter");
}
