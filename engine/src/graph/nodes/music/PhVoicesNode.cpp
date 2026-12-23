#include "graph/nodes/music/PhVoicesNode.hpp"

#include "graph/PhGraphMeta.hpp"
#include "graph/PhSignalChainBuilder.hpp"
#include "graph/nodes/graph/PhGraphInputNode.hpp"
#include "graph/nodes/graph/PhGraphOutputNode.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>

struct PhVoicesNode::Impl {
  int voices = 8;
  bool apart = false;
  PhVoiceStealing stealing = PhVoiceStealing::Oldest;
  bool pedal = true;
  float tail = 0.2f;
  std::shared_ptr<PhAudioParameters> parameters =
      std::make_shared<PhAudioParameters>(PhVoicesParamCount);
  std::shared_ptr<std::atomic<int>> playing =
      std::make_shared<std::atomic<int>>(0);

  void publish() const {
    float values[PhVoicesParamCount];
    values[PhVoicesParamStealing] = static_cast<float>(stealing);
    values[PhVoicesParamPedal] = pedal ? 1.0f : 0.0f;
    values[PhVoicesParamTail] = tail;
    parameters->publish(values, PhVoicesParamCount);
  }
};

PhVoicesNode::PhVoicesNode()
    : PhStartableNode("Voices"), _impl(std::make_unique<Impl>()) {
  _impl->publish();
  // What it starts with; a file's take their place as it is read.
  makeOwnContents();
  for (auto *node : container().nodes())
    if (auto *input = dynamic_cast<PhGraphInputNode *>(node))
      input->setParameters({"notes (events): what it plays"});
    else if (auto *output = dynamic_cast<PhGraphOutputNode *>(node))
      output->setResults({"out (signal)"});
  declareOwnContents(PhAbsentPin::Remove);
}

PhVoicesNode::~PhVoicesNode() = default;

int PhVoicesNode::voices() const { return _impl->voices; }
void PhVoicesNode::setVoices(int count) {
  count = std::clamp(count, 1, kMostVoices);
  if (_impl->voices == count)
    return;
  _impl->voices = count;
  notifyPropertyChanged("voices");
}

PhVoiceStealing PhVoicesNode::stealing() const { return _impl->stealing; }
void PhVoicesNode::setStealing(PhVoiceStealing stealing) {
  if (_impl->stealing == stealing)
    return;
  _impl->stealing = stealing;
  _impl->publish();
  notifyPropertyChanged("stealing");
}

bool PhVoicesNode::pedal() const { return _impl->pedal; }
void PhVoicesNode::setPedal(bool pedal) {
  if (_impl->pedal == pedal)
    return;
  _impl->pedal = pedal;
  _impl->publish();
  notifyPropertyChanged("pedal");
}

float PhVoicesNode::tail() const { return _impl->tail; }
void PhVoicesNode::setTail(float seconds) {
  if (!std::isfinite(seconds))
    return;
  seconds = std::clamp(seconds, 0.0f, 60.0f);
  if (_impl->tail == seconds)
    return;
  _impl->tail = seconds;
  _impl->publish();
  notifyPropertyChanged("tail");
}

bool PhVoicesNode::isApart() const { return _impl->apart; }
void PhVoicesNode::setApart(bool apart) {
  if (_impl->apart == apart)
    return;
  _impl->apart = apart;
  notifyPropertyChanged("apart");
}

int PhVoicesNode::playing() const {
  return _impl->playing->load(std::memory_order_relaxed);
}

PhDiagnostic PhVoicesNode::status() const {
  if (const std::string why = phWhyNotVoice(container()); !why.empty())
    return PhDiagnostic::error(why);
  return ownContentsStatus(false);
}

uint64_t PhVoicesNode::voicesSignature() const {
  return static_cast<uint64_t>(_impl->voices) * 2 + (_impl->apart ? 1 : 0);
}
std::shared_ptr<const PhAudioParameters>
PhVoicesNode::voicesParameters() const {
  return _impl->parameters;
}
std::shared_ptr<std::atomic<int>> PhVoicesNode::playingCount() const {
  return _impl->playing;
}

void PhVoicesNode::rebindInterface() { declareOwnContents(PhAbsentPin::Keep); }
void PhVoicesNode::contentsDeclared() {
  declareOwnContents(PhAbsentPin::KeepWired);
}

PH_REGISTRATION {
  PhEnum<PhVoiceStealing>("VoiceStealing")
      .module("Graph")
      .value("Oldest", PhVoiceStealing::Oldest)
      .value("Quietest", PhVoiceStealing::Quietest)
      .value("None", PhVoiceStealing::None);

  PhType<PhVoicesNode>("VoicesNode")
      .module("Graph")
      .constructor<>()
      .base<PhStartableNode>()
      .typeMeta(PhMeta::Category, "Music")
      .typeMeta(PhMeta::Label, "Voices")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "An instrument that plays chords. Build in it what plays one "
                "note, from its Graph Input's notes to its Graph Output's out: "
                "Notes to Signal, an Oscillator, an Envelope. It sounds once "
                "for each note that is on.")
      .property("voices", &PhVoicesNode::voices, &PhVoicesNode::setVoices)
      .meta(PhMeta::Description, "How many notes there can be at once.")
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, PhVoicesNode::kMostVoices)
      .property("stealing", &PhVoicesNode::stealing, &PhVoicesNode::setStealing)
      .meta(PhMeta::Description,
            "Which note gives way when every voice is held: the oldest, the "
            "quietest, or none, and the new one is not heard.")
      .property("pedal", &PhVoicesNode::pedal, &PhVoicesNode::setPedal)
      .meta(PhMeta::Description,
            "The pedals work as a piano's do: sustain (controller 64) holds "
            "every note, sostenuto (66) those that are on as it goes down, and "
            "soft (67) makes those that begin softer.")
      .property("tail", &PhVoicesNode::tail, &PhVoicesNode::setTail)
      .meta(PhMeta::Description,
            "The longest silence there is in a note that has ended, between "
            "echoes: after it the voice rests, and costs nothing.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 60.0)
      .meta(PhMeta::Step, 0.1)
      .property("apart", &PhVoicesNode::isApart, &PhVoicesNode::setApart)
      .meta(PhMeta::Description,
            "Every voice on a channel of its own, side by side, instead of "
            "all of them mixed.")
      .readOnlyProperty("playing", &PhVoicesNode::playing)
      .meta(PhMeta::Description, "How many voices sound now.")
      .readOnlyProperty("status", &PhVoicesNode::status)
      .meta(PhMeta::Description, "Whether it can sound as it is.");
}
