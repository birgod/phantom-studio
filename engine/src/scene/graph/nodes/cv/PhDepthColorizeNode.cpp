#include "scene/graph/nodes/cv/PhDepthColorizeNode.hpp"

#include "core/PhImage.hpp"
#include "device/depthcamera/PhDepthCamera.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <algorithm>

struct PhDepthColorizeNode::Impl {
  float minDepth = 0.2f;
  float maxDepth = 4.0f;
};

PhDepthColorizeNode::PhDepthColorizeNode() : _impl(std::make_unique<Impl>()) {
  setName("Depth Colorize");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("depth", "image");
  addOutput("image", "image");
}

PhDepthColorizeNode::~PhDepthColorizeNode() = default;

float PhDepthColorizeNode::minDepth() const { return _impl->minDepth; }

void PhDepthColorizeNode::setMinDepth(float metres) {
  metres = std::max(0.0f, metres);
  if (_impl->minDepth == metres)
    return;
  _impl->minDepth = metres;
  notifyPropertyChanged("minDepth");
}

float PhDepthColorizeNode::maxDepth() const { return _impl->maxDepth; }

void PhDepthColorizeNode::setMaxDepth(float metres) {
  metres = std::max(0.0f, metres);
  if (_impl->maxDepth == metres)
    return;
  _impl->maxDepth = metres;
  notifyPropertyChanged("maxDepth");
}

void PhDepthColorizeNode::process() {
  auto ins = getInputs();
  auto outs = getOutputs();
  std::shared_ptr<PhImage> depth =
      ins.empty() ? nullptr : ins[0]->value().getAs<PhImage>();
  std::shared_ptr<PhImage> out =
      depth
          ? PhDepthOps::colorizeDepth(*depth, _impl->minDepth, _impl->maxDepth)
          : nullptr;
  if (!outs.empty())
    outs[0]->setValue(out ? PhVariant(out) : PhVariant());
}

PH_REGISTRATION {
  PhType<PhDepthColorizeNode>("DepthColorizeNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "CV")
      .property(
          "minDepth", [](const PhDepthColorizeNode &n) { return n.minDepth(); },
          [](PhDepthColorizeNode &n, float v) { n.setMinDepth(v); })
      .property(
          "maxDepth", [](const PhDepthColorizeNode &n) { return n.maxDepth(); },
          [](PhDepthColorizeNode &n, float v) { n.setMaxDepth(v); });
}
