#include "graph/nodes/signal/PhSignalOperatorNodes.hpp"

#include "audio/dsp/PhAudioTable.hpp"
#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/control/PhTableResource.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <utility>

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
// --- Rows of a Table --------------------------------------------------------

PhSignalRowsNode::PhSignalRowsNode() {
  // Every frame: what is in a table is written from anywhere.
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  _status.report(_table.status());
}

void PhSignalRowsNode::setTable(PhRef<PhTableResource> table) {
  if (!_table.setTable(std::move(table)))
    return;
  _status.report(_table.status());
  notifyPropertyChanged("table");
}
void PhSignalRowsNode::setColumn(const std::string &column) {
  if (!_table.setColumn(column))
    return;
  _status.report(_table.status());
  notifyPropertyChanged("column");
}
void PhSignalRowsNode::setWrap(bool wrap) {
  if (_wrap == wrap)
    return;
  _wrap = wrap;
  notifyPropertyChanged("wrap");
}

void PhSignalRowsNode::onStart() {
  PhSignalExpressionNode::onStart();
  process();
}
void PhSignalRowsNode::onStop() {
  _table.release();
  PhSignalExpressionNode::onStop();
}
void PhSignalRowsNode::process() {
  _table.sync();
  _status.report(_table.status());
}

std::shared_ptr<PhAudioTable> PhSignalRowsNode::rows() const {
  return _table.numbers();
}
uint64_t PhSignalRowsNode::processorSignature() const {
  return _table.signature() * 4 + (_wrap ? 2 : 0);
}

PhSignalReadRowNode::PhSignalReadRowNode() {
  setName("Read Row");
  addSignalInput("row");
  addSignalOutput("out");
}

PhSignalWriteRowNode::PhSignalWriteRowNode() {
  setName("Write Row");
  addSignalInput("in");
  addSignalInput("row");
  addSignalInput("gate");
  addSignalOutput("out");
}

void PhSignalWriteRowNode::setAdds(bool adds) {
  if (_adds == adds)
    return;
  _adds = adds;
  notifyPropertyChanged("adds");
}

uint64_t PhSignalWriteRowNode::processorSignature() const {
  return PhSignalRowsNode::processorSignature() + (_adds ? 1 : 0);
}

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
  PH_REGISTER_SIGNAL_OPERATOR(
      PhSignalBitAndNode, "SignalBitAndNode",
      "The bits that both a and b have, as whole numbers. A sound between -1 "
      "and 1 is multiplied first, by 32768 for the bits of a CD.");
  PH_REGISTER_SIGNAL_OPERATOR(PhSignalBitOrNode, "SignalBitOrNode",
                              "The bits that a or b has, as whole numbers.");
  PH_REGISTER_SIGNAL_OPERATOR(
      PhSignalBitXorNode, "SignalBitXorNode",
      "The bits that only one of a and b has, as whole numbers.");
  PH_REGISTER_SIGNAL_OPERATOR(PhSignalBitNotNode, "SignalBitNotNode",
                              "Every bit of a whole number the other way: 0 "
                              "becomes -1, and 5 becomes -6.");
  PH_REGISTER_SIGNAL_OPERATOR(
      PhSignalBitShiftNode, "SignalBitShiftNode",
      "The bits of a, as a whole number, moved up by b places, each of which "
      "doubles it, and down when b is below 0.");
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

#define PH_ROWS_PROPERTIES(Class)                                              \
  property("table", &Class::table, &Class::setTable)                           \
      .property("column", &Class::column, &Class::setColumn)                   \
      .meta(PhMeta::OptionsMethod, "columnOptions")                            \
      .meta(PhMeta::Widget, "editableOptions")                                 \
      .method("columnOptions", &Class::columnOptions)                          \
      .meta(PhMeta::ReadOnly)                                                  \
      .readOnlyProperty("status", &Class::status)                              \
      .meta(PhMeta::Description, "Whether it has a column to work with.")

  PH_REGISTER_SIGNAL_OPERATOR(
      PhSignalReadRowNode, "SignalReadRowNode",
      "What is in a row of a Table, counted from 0, and between two rows on "
      "the line from one to the other. What a sound writes there, with Write "
      "Row or a Signal Expression, is read at once.")
      .PH_ROWS_PROPERTIES(PhSignalReadRowNode)
      .property("wrap", &PhSignalReadRowNode::wrap,
                &PhSignalReadRowNode::setWrap)
      .meta(PhMeta::Description,
            "The last row is followed by the first. Off, beyond an end it is "
            "as the end is.");
  PH_REGISTER_SIGNAL_OPERATOR(
      PhSignalWriteRowNode, "SignalWriteRowNode",
      "Puts a sound into the rows of a Table, sample by sample: in goes into "
      "the row that comes in at row, counted from 0, for as long as the gate "
      "is above 0, or always with none. In a group, what reads the rows does "
      "so before this, unless it waits for out.")
      .PH_ROWS_PROPERTIES(PhSignalWriteRowNode)
      .property("wrap", &PhSignalWriteRowNode::wrap,
                &PhSignalWriteRowNode::setWrap)
      .meta(PhMeta::Description,
            "The last row is followed by the first. Off, nothing is written "
            "beyond an end.")
      .property("adds", &PhSignalWriteRowNode::adds,
                &PhSignalWriteRowNode::setAdds)
      .meta(PhMeta::Description,
            "It is added to what is there, rather than put in its place; "
            "between two rows, to each the more the nearer it is.");
#undef PH_ROWS_PROPERTIES
}
