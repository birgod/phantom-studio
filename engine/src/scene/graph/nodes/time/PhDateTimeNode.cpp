#include "scene/graph/nodes/time/PhDateTimeNode.hpp"

#include "core/PhDateTime.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <memory>

PhDateTimeNode::PhDateTimeNode() {
  setName("DateTime");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("datetime", "datetime");
  addOutput("unix", "number");
}

void PhDateTimeNode::process() {
  auto outs = getOutputs();
  auto dt = std::make_shared<PhDateTime>(PhDateTime::now());
  if (outs.size() > 0)
    outs[0]->setValue(PhVariant(dt));
  if (outs.size() > 1)
    outs[1]->setValue(static_cast<double>(dt->toUnixSeconds()));
}

PH_REGISTRATION {
  PhType<PhDateTimeNode>("DateTimeNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Time");
}
