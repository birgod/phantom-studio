#include "graph/nodes/math/PhGradientMapNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

struct PhGradientMapNode::Impl {
  PhGradient gradient{{{0.0f, PhColor(0.0f, 0.0f, 0.0f, 1.0f)},
                       {1.0f, PhColor(1.0f, 1.0f, 1.0f, 1.0f)}}};
};

PhGradientMapNode::PhGradientMapNode() : _impl(std::make_unique<Impl>()) {
  setName("Gradient Map");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("x", "number");
  addOutput("out", "any");
}

PhGradientMapNode::~PhGradientMapNode() = default;

const PhGradient &PhGradientMapNode::gradient() const {
  return _impl->gradient;
}
void PhGradientMapNode::setGradient(const PhGradient &gradient) {
  if (_impl->gradient == gradient)
    return;
  _impl->gradient = gradient;
  notifyPropertyChanged("gradient");
}

void PhGradientMapNode::process() {
  const auto x = static_cast<float>(findInput("x")->value().toReal());
  findOutput("out")->setValue(
      PhVariant(std::make_shared<PhColor>(_impl->gradient.color(x))));
}

PH_REGISTRATION {
  PhType<PhGradientMapNode>("GradientMapNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Math")
      .typeMeta(PhMeta::Description,
                "Gives the colour of a gradient at x, from 0 to 1.")
      .property("gradient", &PhGradientMapNode::gradient,
                &PhGradientMapNode::setGradient)
      .meta(PhMeta::Description, "The colours, over x from 0 to 1.");
}
