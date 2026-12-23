#include "graph/nodes/signal/PhSignalLooperNode.hpp"

#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <format>
#include <utility>

namespace {

using Command = PhAudioLooperCommand;
using State = PhAudioLooperState;

constexpr std::array<std::pair<const char *, Command>, 6> kCommands = {{
    {"record", Command::Record},
    {"play", Command::Play},
    {"stop", Command::Stop},
    {"undo", Command::Undo},
    {"redo", Command::Redo},
    {"clear", Command::Clear},
}};

const char *nameOf(State state) {
  switch (state) {
  case State::Empty:
    break;
  case State::Waiting:
    return "Waiting";
  case State::Recording:
    return "Recording";
  case State::Playing:
    return "Playing";
  case State::Overdubbing:
    return "Overdubbing";
  case State::Stopped:
    return "Stopped";
  }
  return "Empty";
}

} // namespace

struct PhSignalLooperNode::Impl {
  std::shared_ptr<PhAudioLooperLink> link =
      std::make_shared<PhAudioLooperLink>();
  std::array<uint64_t, kCommands.size()> pressed{};
  uint64_t passes = 0;
  uint64_t beganPulse = 0;
};

PhSignalLooperNode::PhSignalLooperNode()
    : PhSignalSettingsNode("Looper", {0.0f, 0.0f, 1.0f, 1.0f, 0.0f}),
      _impl(std::make_unique<Impl>()) {
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  for (const auto &[name, command] : kCommands)
    addExecInput(name);
  addSignalInput("in");
  addSignalInput("pedal");
  addSignalOutput("out");
  addSignalOutput("phase");
  addOutput("state", "string");
  addOutput("recording", "bool");
  addOutput("length", "number");
  addOutput("undos", "number");
  addExecOutput("began");
}
PhSignalLooperNode::~PhSignalLooperNode() = default;

void PhSignalLooperNode::setQuantize(PhSignalLooperStart start) {
  if (quantize() == start)
    return;
  setSetting(PhAudioLooper::Quantize, static_cast<float>(start), 0.0f, 2.0f,
             "quantize");
  notifyPropertyChanged("isQuantized");
}

void PhSignalLooperNode::setLongest(float seconds) {
  if (!std::isfinite(seconds))
    return;
  seconds = std::clamp(seconds, 1.0f, kMostSeconds);
  if (_longest == seconds)
    return;
  _longest = seconds;
  notifyPropertyChanged("longest");
}
void PhSignalLooperNode::setUndoSteps(int steps) {
  steps = std::clamp(steps, 0, kMostUndos);
  if (_undoSteps == steps)
    return;
  _undoSteps = steps;
  notifyPropertyChanged("undoSteps");
}

void PhSignalLooperNode::onStart() {
  PhSignalSettingsNode::onStart();
  // The loop of the last run is gone, and nobody has said so yet.
  PhAudioLooperLink &link = *_impl->link;
  link.state.store(State::Empty);
  link.length.store(0.0);
  link.undos.store(0);
  link.redos.store(0);
}

void PhSignalLooperNode::process() {
  PhAudioLooperLink &link = *_impl->link;
  for (size_t i = 0; i < kCommands.size(); ++i) {
    const uint64_t revision = findInput(kCommands[i].first)->revision();
    if (revision != 0 && revision != _impl->pressed[i])
      link.tell(kCommands[i].second);
    _impl->pressed[i] = revision;
  }
  const State state = link.state.load(std::memory_order_relaxed);
  findOutput("state")->setValue(std::string(nameOf(state)));
  findOutput("recording")
      ->setValue(state == State::Recording || state == State::Overdubbing);
  findOutput("length")->setValue(link.length.load(std::memory_order_relaxed));
  findOutput("undos")->setValue(
      static_cast<double>(link.undos.load(std::memory_order_relaxed)));
  if (const uint64_t passes = link.passes.load(std::memory_order_acquire);
      passes != std::exchange(_impl->passes, passes) && passes != 0)
    findOutput("began")->setValue(++_impl->beganPulse);
}

std::unique_ptr<PhAudioProcessor>
PhSignalLooperNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<PhAudioLooper>(_impl->link, _longest, _undoSteps);
}
int PhSignalLooperNode::outputPortChannels(int output,
                                           std::span<const int> inputs,
                                           int) const {
  return output == 0 && !inputs.empty() ? std::max(1, inputs.front()) : 1;
}
std::string PhSignalLooperNode::whyNotVoice() const {
  return std::format("\"{}\" has room for one loop, and every voice would "
                     "record its own: put it after the voices.",
                     name());
}
uint64_t PhSignalLooperNode::processorSignature() const {
  return uint64_t{std::bit_cast<uint32_t>(_longest)} << 8 |
         static_cast<uint64_t>(_undoSteps);
}

PH_REGISTRATION {
  PhEnum<PhSignalLooperStart>("SignalLooperStart")
      .module("Graph")
      .value("Immediately", PhSignalLooperStart::Immediately)
      .value("Beat", PhSignalLooperStart::Beat)
      .value("Bar", PhSignalLooperStart::Bar);

  using N = PhSignalLooperNode;
  PhType<N>("SignalLooperNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Label, "Looper")
      .typeMeta(PhMeta::Description,
                "Records a loop, plays it, and records more on top of it while "
                "it plays. record is the one pedal of a looper: it records, "
                "then plays, records over it, and plays again. A signal at "
                "pedal does the same each time it rises above 0, at that very "
                "sample. phase goes from 0 to 1 with the loop. The loop is "
                "gone when the scene stops.")
      .property("quantize", &N::quantize, &N::setQuantize)
      .meta(PhMeta::Description,
            "While the clock plays, a recording begins and ends on a beat, a "
            "quarter note, or on a bar. Pressed a little late, it still has "
            "all of what was played since.")
      .readOnlyProperty("isQuantized", &N::isQuantized)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .property("bars", &N::bars, &N::setBars)
      .meta(PhMeta::Description,
            "The recording ends by itself after so many bars. 0 is when it is "
            "pressed again.")
      .meta(PhMeta::EditorVisibleWhen, "isQuantized")
      .meta(PhMeta::EditorVisibleEquals, "true")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 256)
      .property("keep", &N::keep, &N::setKeep)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Description,
            "How much of what is there stays each time it is recorded over: 1 "
            "is all of it, and with 0 the new takes its place.")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .property("through", &N::through, &N::setThrough)
      .meta(PhMeta::Description,
            "What comes in is heard as well as the loop. Off for what is heard "
            "in the room already.")
      .property("inputDelay", &N::inputDelay, &N::setInputDelay)
      .meta(PhMeta::Description,
            "How long after it was played a sound comes in here, by way of the "
            "speakers and the microphone. It is put that much earlier, so that "
            "layers are together.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, PhAudioLooper::kMostLater)
      .meta(PhMeta::Step, 0.001)
      .property("longest", &N::longest, &N::setLongest)
      .meta(
          PhMeta::Description,
          "How long a loop there is room for; it ends by itself there. "
          "Another number empties the looper. A minute in stereo takes 23 MB, "
          "and as much again for each step back.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, N::kMostSeconds)
      .property("undoSteps", &N::undoSteps, &N::setUndoSteps)
      .meta(PhMeta::Description,
            "How many layers can be taken back. Another number empties the "
            "looper.")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, N::kMostUndos);
}
