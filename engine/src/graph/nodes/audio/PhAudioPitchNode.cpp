#include "graph/nodes/audio/PhAudioPitchNode.hpp"

#include "audio/PhAudioListening.hpp"
#include "audio/PhAudioPitch.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace {

constexpr double kLowest = 20.0; // Hz
constexpr double kHighest = 8000.0;

} // namespace

struct PhAudioPitchNode::Impl {
  double lowest = 60.0;
  double highest = 1500.0;
  double clarity = 0.8;
  double quietest = -50.0;

  PhAudioListening sound{2.5 / kLowest};
  PhAudioPitch pitch;
};

PhAudioPitchNode::PhAudioPitchNode() : _impl(std::make_unique<Impl>()) {
  setName("Pitch Detector");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("audio", "audio");
  addSignalInput("signal");
  addOutput("frequency", "number");
  addOutput("note", "number");
  addOutput("clarity", "number");
  addOutput("found", "bool");
}

PhAudioPitchNode::~PhAudioPitchNode() = default;

double PhAudioPitchNode::lowest() const { return _impl->lowest; }
void PhAudioPitchNode::setLowest(double hertz) {
  if (!std::isfinite(hertz))
    return;
  hertz = std::clamp(hertz, kLowest, kHighest);
  if (_impl->lowest == hertz)
    return;
  _impl->lowest = hertz;
  notifyPropertyChanged("lowest");
}

double PhAudioPitchNode::highest() const { return _impl->highest; }
void PhAudioPitchNode::setHighest(double hertz) {
  if (!std::isfinite(hertz))
    return;
  hertz = std::clamp(hertz, kLowest, kHighest);
  if (_impl->highest == hertz)
    return;
  _impl->highest = hertz;
  notifyPropertyChanged("highest");
}

double PhAudioPitchNode::clarity() const { return _impl->clarity; }
void PhAudioPitchNode::setClarity(double clarity) {
  if (!std::isfinite(clarity))
    return;
  clarity = std::clamp(clarity, 0.0, 1.0);
  if (_impl->clarity == clarity)
    return;
  _impl->clarity = clarity;
  notifyPropertyChanged("minimumClarity");
}

double PhAudioPitchNode::quietest() const { return _impl->quietest; }
void PhAudioPitchNode::setQuietest(double decibels) {
  if (!std::isfinite(decibels))
    return;
  decibels = std::clamp(decibels, -120.0, 0.0);
  if (_impl->quietest == decibels)
    return;
  _impl->quietest = decibels;
  notifyPropertyChanged("quietest");
}

bool PhAudioPitchNode::isListener() const {
  return wiredInto("signal") != nullptr;
}

void PhAudioPitchNode::process() {
  Impl &s = *_impl;
  if (!s.sound.listen(findInput("audio")->value(), isListener()))
    return;
  PhAudioPitch::Found found;
  const std::vector<float> mono =
      s.sound.mono(PhAudioPitch::framesFor(s.lowest, s.sound.sampleRate()));
  double power = 0.0;
  for (const float x : mono)
    power += static_cast<double>(x) * x;
  if (!mono.empty() &&
      10.0 * std::log10(
                 std::max(1e-12, power / static_cast<double>(mono.size()))) >=
          s.quietest)
    found = s.pitch.find(mono, s.sound.sampleRate(), s.lowest, s.highest);

  const bool isNote = found.frequency > 0.0 && found.clarity >= s.clarity;
  findOutput("clarity")->setValue(found.clarity);
  findOutput("found")->setValue(isNote);
  if (!isNote)
    return;
  findOutput("frequency")->setValue(found.frequency);
  // As MIDI counts them, 69 the A of 440 Hz, and parts between.
  findOutput("note")->setValue(69.0 +
                               12.0 * std::log2(found.frequency / 440.0));
}

std::unique_ptr<PhAudioProcessor>
PhAudioPitchNode::createProcessor(const PhAudioProcessSetup &setup) const {
  return _impl->sound.createProcessor(setup);
}

void PhAudioPitchNode::onStart() {
  _impl->sound.start();
  findOutput("found")->setValue(false);
}
void PhAudioPitchNode::onUpdate(double deltaTime) {
  _impl->sound.pass(deltaTime);
}

PH_REGISTRATION {
  PhType<PhAudioPitchNode>("AudioPitchNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Audio")
      .typeMeta(PhMeta::Label, "Pitch Detector")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Which note a sound is, of one voice or instrument at a time: "
                "its frequency in hertz, and as a MIDI note with the parts "
                "between. Clarity is how much of a note it is, and found "
                "whether that is enough; while it is not, the last note "
                "stays.")
      .property("lowest", &PhAudioPitchNode::lowest,
                &PhAudioPitchNode::setLowest)
      .meta(PhMeta::Unit, "Hz")
      .meta(PhMeta::Min, kLowest)
      .meta(PhMeta::Max, kHighest)
      .meta(PhMeta::Description,
            "The lowest note there is. The lower, the longer it takes to hear "
            "one: about two rounds of it.")
      .property("highest", &PhAudioPitchNode::highest,
                &PhAudioPitchNode::setHighest)
      .meta(PhMeta::Unit, "Hz")
      .meta(PhMeta::Min, kLowest)
      .meta(PhMeta::Max, kHighest)
      .meta(PhMeta::Description, "The highest note there is.")
      .property("minimumClarity", &PhAudioPitchNode::clarity,
                &PhAudioPitchNode::setClarity)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How clear a note has to be: 1 only a perfectly steady one, and "
            "near 0 any noise.")
      .property("quietest", &PhAudioPitchNode::quietest,
                &PhAudioPitchNode::setQuietest)
      .meta(PhMeta::Unit, "dB")
      .meta(PhMeta::Min, -120.0)
      .meta(PhMeta::Max, 0.0)
      .meta(PhMeta::Description, "What is quieter than this is no note.");
}
