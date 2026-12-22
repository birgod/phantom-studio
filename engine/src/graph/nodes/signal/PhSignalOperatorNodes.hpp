#pragma once

#include "graph/PhSignalExpressionNode.hpp"
#include "reflection/PhApi.hpp"

// The per-sample operators, which work by themselves and are what a signal
// group is built out of.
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
PH_SIGNAL_BINARY_NODE(PhSignalModuloNode, Modulo, "Modulo")
PH_SIGNAL_BINARY_NODE(PhSignalPowerNode, Power, "Power")
PH_SIGNAL_BINARY_NODE(PhSignalMinNode, Min, "Min")
PH_SIGNAL_BINARY_NODE(PhSignalMaxNode, Max, "Max")
PH_SIGNAL_BINARY_NODE(PhSignalLessNode, Less, "Less")
PH_SIGNAL_BINARY_NODE(PhSignalGreaterNode, Greater, "Greater")
PH_SIGNAL_BINARY_NODE(PhSignalEqualNode, Equal, "Equal")

PH_SIGNAL_UNARY_NODE(PhSignalSineNode, Sine, "Sine")
PH_SIGNAL_UNARY_NODE(PhSignalCosineNode, Cosine, "Cosine")
PH_SIGNAL_UNARY_NODE(PhSignalTanhNode, Tanh, "Tanh")
PH_SIGNAL_UNARY_NODE(PhSignalAbsoluteNode, Absolute, "Absolute")
PH_SIGNAL_UNARY_NODE(PhSignalNegateNode, Negate, "Negate")
PH_SIGNAL_UNARY_NODE(PhSignalFloorNode, Floor, "Floor")
PH_SIGNAL_UNARY_NODE(PhSignalSquareRootNode, SquareRoot, "Square Root")
PH_SIGNAL_UNARY_NODE(PhSignalExponentialNode, Exponential, "Exponential")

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

// `a` where `condition` is not 0, and `b` where it is.
class PH_API PhSignalSelectNode : public PhSignalExpressionNode {
public:
  PhSignalSelectNode();

  PhAudioOp expressionOp() const override { return PhAudioOp::Select; }
  int operandCount() const override { return 3; }
};

// What feeds it, some samples ago: last sample's, unless told otherwise.
//
// The reason a group can express a filter at all: it is what a loop may run
// through.
class PH_API PhSignalDelayNode : public PhSignalExpressionNode {
private:
  int _samples = 1;

public:
  static constexpr int kMostSamples = 4096;

  PhSignalDelayNode();

  int samples() const { return _samples; }
  void setSamples(int samples);

  PhAudioOp expressionOp() const override { return PhAudioOp::DelayRead; }
  int operandCount() const override { return 1; }
  int delaySamples() const override { return _samples; }
  uint64_t processorSignature() const override;
};

// Rises from 0 to 1 over and over: what reads a table, drives a rhythm, or
// becomes any other shape.
class PH_API PhSignalPhasorNode : public PhSignalExpressionNode {
private:
  std::shared_ptr<std::atomic<float>> _frequency;

public:
  PhSignalPhasorNode();

  float frequency() const;
  void setFrequency(float hz);

  PhAudioOp expressionOp() const override { return PhAudioOp::Phasor; }
  int operandCount() const override { return 1; }
  std::shared_ptr<const std::atomic<float>> liveValue() const override {
    return _frequency;
  }
};

enum class PhSignalNoiseColor {
  White, // the same everywhere
  Pink,  // the same in every octave
  Brown, // 6 dB less each octave
};

class PH_API PhSignalNoiseNode : public PhSignalExpressionNode {
private:
  PhSignalNoiseColor _color = PhSignalNoiseColor::White;

public:
  PhSignalNoiseNode();

  PhSignalNoiseColor color() const { return _color; }
  void setColor(PhSignalNoiseColor color);

  PhAudioOp expressionOp() const override { return PhAudioOp::Noise; }
  int operandCount() const override { return 0; }
  float immediate() const override { return static_cast<float>(_color); }
  uint64_t processorSignature() const override;
};

// Takes what comes in each time the gate rises above 0, and holds it.
class PH_API PhSignalSampleHoldNode : public PhSignalExpressionNode {
public:
  PhSignalSampleHoldNode();

  PhAudioOp expressionOp() const override { return PhAudioOp::Latch; }
};

// A number of the graph, as a signal: a slider, a sensor, a tween. It moves to
// a new one in a straight line rather than jumping.
class PH_API PhSignalValueNode : public PhSignalExpressionNode {
private:
  std::shared_ptr<std::atomic<float>> _value;
  float _time = 0.02f;

public:
  PhSignalValueNode();

  float value() const;
  void setValue(float value);
  float time() const { return _time; }
  void setTime(float seconds);

  PhAudioOp expressionOp() const override { return PhAudioOp::Glide; }
  int operandCount() const override { return 0; }
  float immediate() const override { return _time; }
  std::shared_ptr<const std::atomic<float>> liveValue() const override {
    return _value;
  }
  uint64_t processorSignature() const override;
};
