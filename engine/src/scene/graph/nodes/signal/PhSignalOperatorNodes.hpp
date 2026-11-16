#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhSignalExpressionNode.hpp"

// The per-sample operators a signal group is built out of.
//
// One file rather than one per node: each is a name, an opcode and how many
// operands it takes, and splitting fifteen of those across fifteen files would
// only make the set harder to read as a set.

// Two signals in, one out.
#define PH_SIGNAL_BINARY_NODE(Class, Op, Label)                                \
  class PH_API Class : public PhSignalExpressionNode {                         \
  public:                                                                      \
    Class() {                                                                  \
      setName(Label);                                                          \
      setExecutionPolicy(PhGraphExecutionPolicy::Manual);                      \
      addSignalInput("a");                                                     \
      addSignalInput("b");                                                     \
      addSignalOutput("out");                                                  \
    }                                                                          \
    PhAudioOp expressionOp() const override { return PhAudioOp::Op; }          \
  };

// One signal in, one out.
#define PH_SIGNAL_UNARY_NODE(Class, Op, Label)                                 \
  class PH_API Class : public PhSignalExpressionNode {                         \
  public:                                                                      \
    Class() {                                                                  \
      setName(Label);                                                          \
      setExecutionPolicy(PhGraphExecutionPolicy::Manual);                      \
      addSignalInput("in");                                                    \
      addSignalOutput("out");                                                  \
    }                                                                          \
    PhAudioOp expressionOp() const override { return PhAudioOp::Op; }          \
    int operandCount() const override { return 1; }                            \
  };

PH_SIGNAL_BINARY_NODE(PhSignalAddNode, Add, "Add")
PH_SIGNAL_BINARY_NODE(PhSignalSubtractNode, Subtract, "Subtract")
PH_SIGNAL_BINARY_NODE(PhSignalMultiplyNode, Multiply, "Multiply")
PH_SIGNAL_BINARY_NODE(PhSignalDivideNode, Divide, "Divide")
PH_SIGNAL_BINARY_NODE(PhSignalMinNode, Min, "Min")
PH_SIGNAL_BINARY_NODE(PhSignalMaxNode, Max, "Max")

PH_SIGNAL_UNARY_NODE(PhSignalSineNode, Sine, "Sine")
PH_SIGNAL_UNARY_NODE(PhSignalCosineNode, Cosine, "Cosine")
PH_SIGNAL_UNARY_NODE(PhSignalTanhNode, Tanh, "Tanh")
PH_SIGNAL_UNARY_NODE(PhSignalAbsoluteNode, Absolute, "Absolute")
PH_SIGNAL_UNARY_NODE(PhSignalNegateNode, Negate, "Negate")

#undef PH_SIGNAL_BINARY_NODE
#undef PH_SIGNAL_UNARY_NODE

// A number, as a signal.
class PH_API PhSignalConstantNode : public PhSignalExpressionNode {
private:
  float _value = 0.0f;

public:
  PhSignalConstantNode();

  float value() const { return _value; }
  void setValue(float value);

  PhAudioOp expressionOp() const override { return PhAudioOp::Constant; }
  int operandCount() const override { return 0; }
  float immediate() const override { return _value; }
  uint64_t processorSignature() const override;
};

// Last sample's value of whatever feeds it.
//
// The only node here that is about time rather than arithmetic, and the reason
// a group can express a filter at all: everything else is a function of now.
class PH_API PhSignalDelayNode : public PhSignalExpressionNode {
public:
  PhSignalDelayNode();

  PhAudioOp expressionOp() const override { return PhAudioOp::DelayRead; }
  int operandCount() const override { return 1; }
};
