#include "graph/nodes/math/PhCurveMapNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

struct PhCurveMapNode::Impl {
  PhAnimationChannel curve;
};

PhCurveMapNode::PhCurveMapNode() : _impl(std::make_unique<Impl>()) {
  _impl->curve.setKeys({{0.0, 0.0}, {1.0, 1.0}});
  setName("Curve Map");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("x", "number");
  addOutput("out", "number");
}

PhCurveMapNode::~PhCurveMapNode() = default;

const PhAnimationChannel &PhCurveMapNode::curve() const { return _impl->curve; }
void PhCurveMapNode::setCurve(const PhAnimationChannel &curve) {
  _impl->curve = curve;
  notifyPropertyChanged("curve");
}

void PhCurveMapNode::process() {
  const double x = findInput("x")->value().toReal();
  findOutput("out")->setValue(_impl->curve.empty() ? x
                                                   : _impl->curve.evaluate(x));
}

PH_REGISTRATION {
  PhType<PhCurveMapNode>("CurveMapNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Math")
      .typeMeta(PhMeta::Description,
                "Gives the height of a drawn curve at x, from 0 to 1.")
      .property("curve", &PhCurveMapNode::curve, &PhCurveMapNode::setCurve)
      .meta(PhMeta::Description, "What comes out, over x from 0 to 1.");
}
