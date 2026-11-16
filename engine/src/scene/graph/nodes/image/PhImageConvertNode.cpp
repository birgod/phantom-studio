#include "scene/graph/nodes/image/PhImageConvertNode.hpp"

#include "core/PhImageOps.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

struct PhImageConvertNode::Impl {
  PhPixelFormat target = PhPixelFormat::RGBA8;
};

PhImageConvertNode::PhImageConvertNode() : _impl(std::make_unique<Impl>()) {
  setName("Image Convert");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("image", "image");
  addOutput("image", "image");
}

PhImageConvertNode::~PhImageConvertNode() = default;

PhPixelFormat PhImageConvertNode::targetFormat() const { return _impl->target; }
void PhImageConvertNode::setTargetFormat(PhPixelFormat format) {
  if (_impl->target == format)
    return;
  _impl->target = format;
  notifyPropertyChanged("targetFormat");
}

void PhImageConvertNode::process() {
  auto ins = getInputs();
  auto outs = getOutputs();
  std::shared_ptr<PhImage> src =
      ins.empty() ? nullptr : ins[0]->value().getAs<PhImage>();
  std::shared_ptr<PhImage> out =
      src ? PhImageOps::convert(*src, _impl->target) : nullptr;
  if (!outs.empty())
    outs[0]->setValue(out ? PhVariant(out) : PhVariant());
}

PH_REGISTRATION {
  PhType<PhImageConvertNode>("ImageConvertNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Image")
      // PhPixelFormat is declared by PhImage as "PixelFormat". Redeclaring it
      // here appended these values to that same enum -- one enum type has one
      // PhEnumInfo -- so the image's own format listed R8 twice.
      .property(
          "targetFormat",
          [](const PhImageConvertNode &n) {
            return static_cast<int>(n.targetFormat());
          },
          [](PhImageConvertNode &n, int v) {
            n.setTargetFormat(static_cast<PhPixelFormat>(v));
          })
      .meta(PhMeta::Enum, "PixelFormat");
}
