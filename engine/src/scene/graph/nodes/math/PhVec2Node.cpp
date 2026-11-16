#include "scene/graph/nodes/math/PhVec2Node.hpp"

#include "math/PhVector.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <memory>

PhVec2Node::PhVec2Node() {
  setName("Vec2");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("x", "number");
  addInput("y", "number");
  addOutput("vec", "vec2");
}

void PhVec2Node::process() {
  auto ins = getInputs();
  auto outs = getOutputs();
  const float x =
      ins.size() > 0 ? static_cast<float>(ins[0]->value().toReal()) : 0.0f;
  const float y =
      ins.size() > 1 ? static_cast<float>(ins[1]->value().toReal()) : 0.0f;
  if (!outs.empty())
    outs.front()->setValue(PhVariant(std::make_shared<PhVector2f>(x, y)));
}

PH_REGISTRATION {
  PhType<PhVec2Node>("Vec2Node")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Math");
}
