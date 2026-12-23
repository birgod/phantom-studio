#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "graph/PhSignalExpressionNode.hpp"
#include "graph/PhSignalTable.hpp"
#include "reflection/PhApi.hpp"

class PhTableResource;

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

PH_SIGNAL_BINARY_NODE(PhSignalBitAndNode, BitAnd, "Bit And")
PH_SIGNAL_BINARY_NODE(PhSignalBitOrNode, BitOr, "Bit Or")
PH_SIGNAL_BINARY_NODE(PhSignalBitXorNode, BitXor, "Bit Xor")
PH_SIGNAL_BINARY_NODE(PhSignalBitShiftNode, BitShift, "Bit Shift")

PH_SIGNAL_UNARY_NODE(PhSignalSineNode, Sine, "Sine")
PH_SIGNAL_UNARY_NODE(PhSignalCosineNode, Cosine, "Cosine")
PH_SIGNAL_UNARY_NODE(PhSignalTanhNode, Tanh, "Tanh")
PH_SIGNAL_UNARY_NODE(PhSignalAbsoluteNode, Absolute, "Absolute")
PH_SIGNAL_UNARY_NODE(PhSignalNegateNode, Negate, "Negate")
PH_SIGNAL_UNARY_NODE(PhSignalFloorNode, Floor, "Floor")
PH_SIGNAL_UNARY_NODE(PhSignalSquareRootNode, SquareRoot, "Square Root")
PH_SIGNAL_UNARY_NODE(PhSignalExponentialNode, Exponential, "Exponential")
PH_SIGNAL_UNARY_NODE(PhSignalBitNotNode, BitNot, "Bit Not")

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

// What reads and writes the rows of a Table: whatever one writes, all that have
// the same column read at once.
class PH_API PhSignalRowsNode : public PhSignalExpressionNode {
private:
  PhSignalTable _table;
  bool _wrap = true;
  PhStatus _status{this};

protected:
  PhSignalRowsNode();

  void onStart() override;
  void onStop() override;

public:
  PhRef<PhTableResource> table() const { return _table.table(); }
  void setTable(PhRef<PhTableResource> table);
  const std::string &column() const { return _table.column(); }
  void setColumn(const std::string &column);
  std::string columnOptions() const { return _table.columnOptions(); }
  // The last row is followed by the first; off, there is nothing beyond.
  bool wrap() const { return _wrap; }
  void setWrap(bool wrap);

  PhDiagnostic status() const { return _status.get(); }

  void process() override;

  float immediate() const override { return _wrap ? 1.0f : 0.0f; }
  std::shared_ptr<PhAudioTable> rows() const override;
  uint64_t processorSignature() const override;
};

// What is in a row, and between two of them on the line from one to the other.
class PH_API PhSignalReadRowNode : public PhSignalRowsNode {
public:
  PhSignalReadRowNode();

  PhAudioOp expressionOp() const override { return PhAudioOp::TableRead; }
  int operandCount() const override { return 1; }
};

// Puts what comes in into a row, or adds it to what is there, for as long as
// the gate is above 0. In a group everything else has read by then, but for
// what waits for `out`.
class PH_API PhSignalWriteRowNode : public PhSignalRowsNode {
private:
  bool _adds = false;

public:
  PhSignalWriteRowNode();

  bool adds() const { return _adds; }
  void setAdds(bool adds);

  PhAudioOp expressionOp() const override {
    return _adds ? PhAudioOp::TableAdd : PhAudioOp::TableWrite;
  }
  int operandCount() const override { return 3; }
  // Always, with no gate.
  float unwired(int operand) const override {
    return operand == 2 ? 1.0f : 0.0f;
  }
  bool isListener() const override { return true; }
  uint64_t processorSignature() const override;
};
