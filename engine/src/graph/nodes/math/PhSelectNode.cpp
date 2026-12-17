#include "graph/nodes/math/PhSelectNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

PhSelectNode::PhSelectNode() {
  setName("Select");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("cond", "bool");
  addInput("a", "any");
  addInput("b", "any");
  addOutput("out", "any");
}

void PhSelectNode::process() {
  auto ins = getInputs();
  auto outs = getOutputs();
  if (ins.size() < 3 || outs.empty())
    return;
  const PhVariant &c = ins[0]->value();
  const bool cond = c.isBool()      ? c.toBool()
                    : c.isNumeric() ? c.toReal() != 0.0
                                    : false;
  outs.front()->setValue(cond ? ins[1]->value() : ins[2]->value());
}

PH_REGISTRATION {
  PhType<PhSelectNode>("SelectNode")
      .module("Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Math");
}
