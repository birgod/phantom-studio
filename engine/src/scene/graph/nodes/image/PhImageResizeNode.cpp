#include "scene/graph/nodes/image/PhImageResizeNode.hpp"

#include "core/PhImage.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

struct PhImageResizeNode::Impl {
  int width = 256;
  int height = 256;
  PhImageOps::ResizeFilter filter = PhImageOps::ResizeFilter::Bilinear;
};

PhImageResizeNode::PhImageResizeNode() : _impl(std::make_unique<Impl>()) {
  setName("Image Resize");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("image", "image");
  addOutput("image", "image");
}

PhImageResizeNode::~PhImageResizeNode() = default;

int PhImageResizeNode::width() const { return _impl->width; }
void PhImageResizeNode::setWidth(int width) {
  if (_impl->width == width)
    return;
  _impl->width = width;
  notifyPropertyChanged("width");
}

int PhImageResizeNode::height() const { return _impl->height; }
void PhImageResizeNode::setHeight(int height) {
  if (_impl->height == height)
    return;
  _impl->height = height;
  notifyPropertyChanged("height");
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
  auto ins = getInputs();
  auto outs = getOutputs();
  std::shared_ptr<PhImage> src =
      ins.empty() ? nullptr : ins[0]->value().getAs<PhImage>();
  std::shared_ptr<PhImage> out =
      src ? PhImageOps::resize(*src, _impl->width, _impl->height, _impl->filter)
          : nullptr;
  if (!outs.empty())
    outs[0]->setValue(out ? PhVariant(out) : PhVariant());
}

PH_REGISTRATION {
  PhType<PhImageResizeNode>("ImageResizeNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Image")
      .begin_enum<PhImageOps::ResizeFilter>("ResizeFilter")
      .value("Nearest", PhImageOps::ResizeFilter::Nearest)
      .value("Bilinear", PhImageOps::ResizeFilter::Bilinear)
      .end_enum()
      .property(
          "width", [](const PhImageResizeNode &n) { return n.width(); },
          [](PhImageResizeNode &n, int v) { n.setWidth(v); })
      .property(
          "height", [](const PhImageResizeNode &n) { return n.height(); },
          [](PhImageResizeNode &n, int v) { n.setHeight(v); })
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
