#include "graph/nodes/signal/PhSignalOperatorNodes.hpp"

#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"

#include <bit>

PhSignalConstantNode::PhSignalConstantNode() {
  setName("Constant");
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  addSignalOutput("out");
}

void PhSignalConstantNode::setValue(float value) {
  if (_value == value)
    return;
  _value = value;
  notifyPropertyChanged("value");
}

uint64_t PhSignalConstantNode::processorSignature() const {
  // The value is baked into the folded program, so changing it is a new
  // program -- unlike a block processor's parameters, which travel on their
  // own. Folding trades that away for being able to run per sample.
  return std::bit_cast<uint32_t>(_value);
}

PhSignalDelayNode::PhSignalDelayNode() {
  setName("Delay");
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  addSignalInput("in");
  addSignalOutput("out");
}

// Every operator is registered the same way, so the list reads as a list. A
// macro rather than a template because PhType's builder is all explicit
// template arguments, which inside a template would need `template` on every
// one of them and read as anything but a list.
#define PH_REGISTER_SIGNAL_OPERATOR(Class, Name)                               \
  PhType<Class>(Name)                                                          \
      .module("Graph")                                                         \
      .constructor<>()                                                         \
      .base_class<PhGraphNode>()                                               \
      .type_meta(PhMeta::Category, "Signal")                                   \
      .type_meta(PhMeta::LiveOnly)

PH_REGISTRATION {
  PH_REGISTER_SIGNAL_OPERATOR(PhSignalAddNode, "SignalAddNode");
  PH_REGISTER_SIGNAL_OPERATOR(PhSignalSubtractNode, "SignalSubtractNode");
  PH_REGISTER_SIGNAL_OPERATOR(PhSignalMultiplyNode, "SignalMultiplyNode");
  PH_REGISTER_SIGNAL_OPERATOR(PhSignalDivideNode, "SignalDivideNode");
  PH_REGISTER_SIGNAL_OPERATOR(PhSignalMinNode, "SignalMinNode");
  PH_REGISTER_SIGNAL_OPERATOR(PhSignalMaxNode, "SignalMaxNode");
  PH_REGISTER_SIGNAL_OPERATOR(PhSignalSineNode, "SignalSineNode");
  PH_REGISTER_SIGNAL_OPERATOR(PhSignalCosineNode, "SignalCosineNode");
  PH_REGISTER_SIGNAL_OPERATOR(PhSignalTanhNode, "SignalTanhNode");
  PH_REGISTER_SIGNAL_OPERATOR(PhSignalAbsoluteNode, "SignalAbsoluteNode");
  PH_REGISTER_SIGNAL_OPERATOR(PhSignalNegateNode, "SignalNegateNode");
  PH_REGISTER_SIGNAL_OPERATOR(PhSignalDelayNode, "SignalDelayNode");

  PhType<PhSignalConstantNode>("SignalConstantNode")
      .module("Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Signal")
      .type_meta(PhMeta::LiveOnly)
      .property("value", &PhSignalConstantNode::value,
                &PhSignalConstantNode::setValue);
}
