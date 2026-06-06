#include "PhLogNode.hpp"
#include "PhGraphPort.hpp"
#include "PhLogger.hpp"
#include "PhReflection.hpp"

struct PhLogNode::Impl {
  PhVariant lastValue;
};

PhLogNode::PhLogNode() : _impl(std::make_unique<Impl>()) {
  setName("Log");
  addInput("in", "any");
}

PhLogNode::~PhLogNode() = default;

const PhVariant &PhLogNode::lastValue() const { return _impl->lastValue; }
std::string PhLogNode::lastValueString() const {
  return _impl->lastValue.isValid() ? _impl->lastValue.toString()
                                    : std::string{};
}

void PhLogNode::process() {
  auto ins = getInputs();
  if (ins.empty())
    return;
  _impl->lastValue = ins.front()->value();
  PH_LOG_INFO("[Graph] {} = {}", getName(), _impl->lastValue.toString());
  notifyPropertyChanged("lastValue");
}

PH_REGISTRATION {
  PhType<PhLogNode>("PhLogNode")
      .constructor<>()
      .base_class<PhGraphNode>()
      .readonly_property("lastValue", &PhLogNode::lastValueString);
}
