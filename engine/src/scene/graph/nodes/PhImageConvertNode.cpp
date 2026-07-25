#include "PhImageConvertNode.hpp"
#include "PhGraphPort.hpp"
#include "PhImageOps.hpp"
#include "PhReflection.hpp"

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
  PhType<PhImageConvertNode>("PhImageConvertNode")
      .module("Phantom.Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Image")
      .begin_enum<PhPixelFormat>("ConvertFormat")
      .value("R8", PhPixelFormat::R8)
      .value("RGB8", PhPixelFormat::RGB8)
      .value("RGBA8", PhPixelFormat::RGBA8)
      .value("BGR8", PhPixelFormat::BGR8)
      .value("BGRA8", PhPixelFormat::BGRA8)
      .end_enum()
      .property(
          "targetFormat",
          [](const PhImageConvertNode &n) {
            return static_cast<int>(n.targetFormat());
          },
          [](PhImageConvertNode &n, int v) {
            n.setTargetFormat(static_cast<PhPixelFormat>(v));
          })
      .property_meta(PhMeta::Enum, "ConvertFormat");
}
