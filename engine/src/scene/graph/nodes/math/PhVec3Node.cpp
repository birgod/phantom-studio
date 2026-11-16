#include "scene/graph/nodes/math/PhVec3Node.hpp"

#include "math/PhVector.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <memory>

PhVec3Node::PhVec3Node() {
  setName("Vec3");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("x", "number");
  addInput("y", "number");
  addInput("z", "number");
  addOutput("vec", "vec3");
}

void PhVec3Node::process() {
  auto ins = getInputs();
  auto outs = getOutputs();
  const float x =
      ins.size() > 0 ? static_cast<float>(ins[0]->value().toReal()) : 0.0f;
  const float y =
      ins.size() > 1 ? static_cast<float>(ins[1]->value().toReal()) : 0.0f;
  const float z =
      ins.size() > 2 ? static_cast<float>(ins[2]->value().toReal()) : 0.0f;
  if (!outs.empty())
    outs.front()->setValue(PhVariant(std::make_shared<PhVector3f>(x, y, z)));
}

PH_REGISTRATION {
  PhType<PhVec3Node>("Vec3Node")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Math");
}
