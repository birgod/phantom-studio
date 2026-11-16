#include "scene/graph/nodes/math/PhSplitVec2Node.hpp"

#include "math/PhVector.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

PhSplitVec2Node::PhSplitVec2Node() {
  setName("Split Vec2");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("vec", "vec2");
  addOutput("x", "number");
  addOutput("y", "number");
}

void PhSplitVec2Node::process() {
  auto ins = getInputs();
  auto outs = getOutputs();
  const auto vec = ins.empty() ? nullptr : ins[0]->value().getAs<PhVector2f>();
  const PhVector2f v = vec ? *vec : PhVector2f::Zero();
  if (outs.size() > 1) {
    outs[0]->setValue(static_cast<double>(v.x()));
    outs[1]->setValue(static_cast<double>(v.y()));
  }
}

PH_REGISTRATION {
  PhType<PhSplitVec2Node>("SplitVec2Node")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Math");
}
