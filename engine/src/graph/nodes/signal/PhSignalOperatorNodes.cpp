#include "graph/nodes/signal/PhSignalOperatorNodes.hpp"

#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <bit>
#include <cmath>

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

void PhSignalDelayNode::setSamples(int samples) {
  samples = std::clamp(samples, 1, kMostSamples);
  if (_samples == samples)
    return;
  _samples = samples;
  notifyPropertyChanged("samples");
}

uint64_t PhSignalDelayNode::processorSignature() const {
  return static_cast<uint64_t>(_samples);
}

PhSignalSelectNode::PhSignalSelectNode() {
  setName("Select");
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  addSignalInput("condition");
  addSignalInput("a");
  addSignalInput("b");
  addSignalOutput("out");
}

PhSignalPhasorNode::PhSignalPhasorNode()
    : _frequency(std::make_shared<std::atomic<float>>(1.0f)) {
  setName("Phasor");
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  addSignalInput("fm");
  addSignalOutput("out");
}

float PhSignalPhasorNode::frequency() const { return _frequency->load(); }
void PhSignalPhasorNode::setFrequency(float hz) {
  if (!std::isfinite(hz) || _frequency->load() == hz)
    return;
  _frequency->store(hz);
  notifyPropertyChanged("frequency");
}

PhSignalNoiseNode::PhSignalNoiseNode() {
  setName("Noise");
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  addSignalOutput("out");
}

void PhSignalNoiseNode::setColor(PhSignalNoiseColor color) {
  if (_color == color)
    return;
  _color = color;
  notifyPropertyChanged("color");
}

uint64_t PhSignalNoiseNode::processorSignature() const {
  return static_cast<uint64_t>(_color);
}

PhSignalSampleHoldNode::PhSignalSampleHoldNode() {
  setName("Sample and Hold");
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  addSignalInput("in");
  addSignalInput("gate");
  addSignalOutput("out");
}

PhSignalValueNode::PhSignalValueNode()
    : _value(std::make_shared<std::atomic<float>>(0.0f)) {
  setName("Value to Signal");
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  addSignalOutput("out");
}

float PhSignalValueNode::value() const { return _value->load(); }
void PhSignalValueNode::setValue(float value) {
  if (!std::isfinite(value) || _value->load() == value)
    return;
  _value->store(value);
  notifyPropertyChanged("value");
}

void PhSignalValueNode::setTime(float seconds) {
  seconds = std::isfinite(seconds) ? std::max(0.0f, seconds) : 0.0f;
  if (_time == seconds)
    return;
  _time = seconds;
  notifyPropertyChanged("time");
}

uint64_t PhSignalValueNode::processorSignature() const {
  return std::bit_cast<uint32_t>(_time);
}

// Every operator is registered the same way, so the list reads as a list. A
// macro rather than a template because PhType's builder is all explicit
// template arguments, which inside a template would need `template` on every
// one of them and read as anything but a list.
#define PH_REGISTER_SIGNAL_OPERATOR(Class, Name, Text)                         \
  PhType<Class>(Name)                                                          \
      .module("Graph")                                                         \
      .constructor<>()                                                         \
      .base<PhGraphNode>()                                                     \
      .typeMeta(PhMeta::Category, "Signal")                                    \
      .typeMeta(PhMeta::LiveOnly)                                              \
      .typeMeta(PhMeta::Description, Text)

PH_REGISTRATION {
  PH_REGISTER_SIGNAL_OPERATOR(PhSignalAddNode, "SignalAddNode",
                              "a and b together.");
  PH_REGISTER_SIGNAL_OPERATOR(PhSignalSubtractNode, "SignalSubtractNode",
                              "a less b.");
  PH_REGISTER_SIGNAL_OPERATOR(
      PhSignalMultiplyNode, "SignalMultiplyNode",
      "a times b: one signal turns the other up and down.");
  PH_REGISTER_SIGNAL_OPERATOR(PhSignalDivideNode, "SignalDivideNode",
                              "a over b; 0 where b is 0.");
  PH_REGISTER_SIGNAL_OPERATOR(PhSignalModuloNode, "SignalModuloNode",
                              "What is left of a over b. It has the sign of b, "
                              "so what falls wraps like what rises.");
  PH_REGISTER_SIGNAL_OPERATOR(PhSignalPowerNode, "SignalPowerNode",
                              "a to the power b.");
  PH_REGISTER_SIGNAL_OPERATOR(PhSignalMinNode, "SignalMinNode",
                              "The lower of a and b.");
  PH_REGISTER_SIGNAL_OPERATOR(PhSignalMaxNode, "SignalMaxNode",
                              "The higher of a and b.");
  PH_REGISTER_SIGNAL_OPERATOR(PhSignalLessNode, "SignalLessNode",
                              "1 where a is less than b, and 0 elsewhere.");
  PH_REGISTER_SIGNAL_OPERATOR(PhSignalGreaterNode, "SignalGreaterNode",
                              "1 where a is greater than b, and 0 elsewhere.");
  PH_REGISTER_SIGNAL_OPERATOR(PhSignalEqualNode, "SignalEqualNode",
                              "1 where a is exactly b, and 0 elsewhere.");
  PH_REGISTER_SIGNAL_OPERATOR(
      PhSignalSelectNode, "SignalSelectNode",
      "a where the condition is not 0, and b where it is.");
  PH_REGISTER_SIGNAL_OPERATOR(PhSignalSineNode, "SignalSineNode",
                              "The sine of an angle in radians.");
  PH_REGISTER_SIGNAL_OPERATOR(PhSignalCosineNode, "SignalCosineNode",
                              "The cosine of an angle in radians.");
  PH_REGISTER_SIGNAL_OPERATOR(
      PhSignalTanhNode, "SignalTanhNode",
      "Bends what is loud towards 1, and never past it.");
  PH_REGISTER_SIGNAL_OPERATOR(PhSignalAbsoluteNode, "SignalAbsoluteNode",
                              "Without the sign.");
  PH_REGISTER_SIGNAL_OPERATOR(PhSignalNegateNode, "SignalNegateNode",
                              "Upside down.");
  PH_REGISTER_SIGNAL_OPERATOR(PhSignalFloorNode, "SignalFloorNode",
                              "The whole number at or below it.");
  PH_REGISTER_SIGNAL_OPERATOR(PhSignalSquareRootNode, "SignalSquareRootNode",
                              "The square root; 0 of anything negative.");
  PH_REGISTER_SIGNAL_OPERATOR(PhSignalExponentialNode, "SignalExponentialNode",
                              "e to the power of what comes in.");
  PH_REGISTER_SIGNAL_OPERATOR(PhSignalSampleHoldNode, "SignalSampleHoldNode",
                              "Takes what comes in each time the gate rises "
                              "above 0, and holds it until the next.");
  PH_REGISTER_SIGNAL_OPERATOR(PhSignalDelayNode, "SignalDelayNode",
                              "What comes in, some samples later. In a group "
                              "a loop may run through it.")
      .property("samples", &PhSignalDelayNode::samples,
                &PhSignalDelayNode::setSamples)
      .meta(PhMeta::Description, "How many samples later.")
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, PhSignalDelayNode::kMostSamples);

  PH_REGISTER_SIGNAL_OPERATOR(PhSignalConstantNode, "SignalConstantNode",
                              "A number, as a signal.")
      .property("value", &PhSignalConstantNode::value,
                &PhSignalConstantNode::setValue);

  PH_REGISTER_SIGNAL_OPERATOR(PhSignalPhasorNode, "SignalPhasorNode",
                              "Rises from 0 to 1 over and over.")
      .property("frequency", &PhSignalPhasorNode::frequency,
                &PhSignalPhasorNode::setFrequency)
      .meta(PhMeta::Description,
            "How many times a second. What comes in at fm is added to it.");

  PhEnum<PhSignalNoiseColor>("SignalNoiseColor")
      .module("Graph")
      .value("White", PhSignalNoiseColor::White)
      .value("Pink", PhSignalNoiseColor::Pink)
      .value("Brown", PhSignalNoiseColor::Brown);
  PH_REGISTER_SIGNAL_OPERATOR(PhSignalNoiseNode, "SignalNoiseNode",
                              "Noise, between -1 and 1.")
      .property("color", &PhSignalNoiseNode::color,
                &PhSignalNoiseNode::setColor)
      .meta(PhMeta::Description,
            "White is as strong at every frequency, Pink in every octave, and "
            "Brown falls faster still.");

  PH_REGISTER_SIGNAL_OPERATOR(PhSignalValueNode, "SignalValueNode",
                              "A number of the graph, as a signal.")
      .property("value", &PhSignalValueNode::value,
                &PhSignalValueNode::setValue)
      .meta(PhMeta::Description, "The number, or where it goes to.")
      .property("time", &PhSignalValueNode::time, &PhSignalValueNode::setTime)
      .meta(PhMeta::Description,
            "How long it takes to get to a new one, in seconds.")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01);
}
