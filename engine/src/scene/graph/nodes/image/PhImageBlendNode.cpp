#include "scene/graph/nodes/image/PhImageBlendNode.hpp"

#include "core/PhImage.hpp"
#include "math/PhMath.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

struct PhImageBlendNode::Impl {
  PhImageOps::BlendMode mode = PhImageOps::BlendMode::Normal;
  float opacity = 1.0f;
};

PhImageBlendNode::PhImageBlendNode() : _impl(std::make_unique<Impl>()) {
  setName("Image Blend");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("base", "image");
  addInput("over", "image");
  addOutput("image", "image");
}

PhImageBlendNode::~PhImageBlendNode() = default;

PhImageOps::BlendMode PhImageBlendNode::mode() const { return _impl->mode; }
void PhImageBlendNode::setMode(PhImageOps::BlendMode mode) {
  if (_impl->mode == mode)
    return;
  _impl->mode = mode;
  notifyPropertyChanged("mode");
}

float PhImageBlendNode::opacity() const { return _impl->opacity; }
void PhImageBlendNode::setOpacity(float opacity) {
  if (fuzzyEqual(_impl->opacity, opacity))
    return;
  _impl->opacity = opacity;
  notifyPropertyChanged("opacity");
}

void PhImageBlendNode::process() {
  auto ins = getInputs();
  auto outs = getOutputs();
  std::shared_ptr<PhImage> base =
      ins.size() > 0 ? ins[0]->value().getAs<PhImage>() : nullptr;
  std::shared_ptr<PhImage> over =
      ins.size() > 1 ? ins[1]->value().getAs<PhImage>() : nullptr;

  std::shared_ptr<PhImage> out;
  if (base && over)
    out = PhImageOps::blend(*base, *over, _impl->mode, _impl->opacity);
  else if (base)
    out = base; // pass through when only the base is connected
  if (!outs.empty())
    outs[0]->setValue(out ? PhVariant(out) : PhVariant());
}

PH_REGISTRATION {
  PhType<PhImageBlendNode>("ImageBlendNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Image")
      .begin_enum<PhImageOps::BlendMode>("ImageBlendMode")
      .value("Normal", PhImageOps::BlendMode::Normal)
      .value("Add", PhImageOps::BlendMode::Add)
      .value("Multiply", PhImageOps::BlendMode::Multiply)
      .value("Screen", PhImageOps::BlendMode::Screen)
      .end_enum()
      .property(
          "mode",
          [](const PhImageBlendNode &n) { return static_cast<int>(n.mode()); },
          [](PhImageBlendNode &n, int v) {
            n.setMode(static_cast<PhImageOps::BlendMode>(v));
          })
      .meta(PhMeta::Enum, "ImageBlendMode")
      .property(
          "opacity", [](const PhImageBlendNode &n) { return n.opacity(); },
          [](PhImageBlendNode &n, float v) { n.setOpacity(v); });
}
