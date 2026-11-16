#include "scene/graph/nodes/math/PhLerpNode.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

PhLerpNode::PhLerpNode() {
  setName("Lerp");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("a", "number");
  addInput("b", "number");
  addInput("t", "number");
  addOutput("out", "number");
}

void PhLerpNode::process() {
  auto ins = getInputs();
  auto outs = getOutputs();
  const double a = ins.size() > 0 ? ins[0]->value().toReal() : 0.0;
  const double b = ins.size() > 1 ? ins[1]->value().toReal() : 0.0;
  const double t = ins.size() > 2 ? ins[2]->value().toReal() : 0.0;
  if (!outs.empty())
    outs.front()->setValue(a + (b - a) * t);
}

PH_REGISTRATION {
  PhType<PhLerpNode>("LerpNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Math");
}
