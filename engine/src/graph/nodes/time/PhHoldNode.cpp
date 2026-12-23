#include "graph/nodes/time/PhHoldNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

#include <cstdint>
#include <utility>

namespace {
bool truthy(const PhVariant &value) {
  if (value.isBool())
    return value.toBool();
  return value.isNumeric() && value.toReal() != 0.0;
}
} // namespace

struct PhHoldNode::Impl {
  bool first = true; // nothing was kept since the start
  uint64_t seenSample = 0;
};

PhHoldNode::PhHoldNode() : _impl(std::make_unique<Impl>()) {
  setName("Hold");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("value", "any");
  addExecInput("sample");
  addInput("follow", "bool");
  addOutput("out", "any");
  addExecOutput("sampled");
}

PhHoldNode::~PhHoldNode() = default;

void PhHoldNode::process() {
  const PhVariant &value = findInput("value")->value();
  const PhVariant &follow = findInput("follow")->value();
  const uint64_t sample = findInput("sample")->revision();
  const bool sampled = std::exchange(_impl->seenSample, sample) != sample;
  if (sampled || _impl->first || truthy(follow)) {
    _impl->first = !value.isValid();
    findOutput("out")->setValue(value);
  }
  if (sampled)
    trigger("sampled");
}

void PhHoldNode::onStart() {
  _impl->first = true;
  _impl->seenSample = findInput("sample")->revision();
}

PH_REGISTRATION {
  PhType<PhHoldNode>("HoldNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Time")
      .typeMeta(PhMeta::Description,
                "Keeps a value of any type as it was at the last sample, or "
                "when follow was last on.");
}
